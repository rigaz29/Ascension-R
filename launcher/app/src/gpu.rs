//! egui's triangles through Direct3D 11, shown by a swap chain that flips, one frame ahead at most.
//!
//! Not eframe's own ways, measured on Windows 11 with an RX 6700 XT: OpenGL kept each frame waiting for 46 ms, and wgpu
//! on Direct3D 12 took a whole core with nothing to draw and 260 MB.

use egui::epaint::{ImageDelta, Primitive, Vertex};
use egui::{ClippedPrimitive, TextureFilter, TextureId, TexturesDelta};
use std::collections::HashMap;
use std::ffi::c_void;
use windows::Win32::Foundation::{CloseHandle, HANDLE, HMODULE, HWND, RECT};
use windows::Win32::Graphics::Direct3D::*;
use windows::Win32::Graphics::Direct3D11::*;
use windows::Win32::Graphics::Dxgi::{Common::*, *};
use windows::Win32::System::Threading::WaitForSingleObject;
use windows::core::{Interface, Result, s};

const FLAGS: DXGI_SWAP_CHAIN_FLAG = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

struct Picture {
    texture: ID3D11Texture2D,
    view: ID3D11ShaderResourceView,
    nearest: bool,
}

/// A buffer written anew each frame, made larger when it has to be.
struct Buffer {
    buffer: Option<ID3D11Buffer>,
    size: usize,
    bind: D3D11_BIND_FLAG,
}

pub struct Gpu {
    device: ID3D11Device,
    context: ID3D11DeviceContext,
    swap: IDXGISwapChain2,
    /// Set when the swap chain takes the next frame.
    ready: HANDLE,
    target: Option<ID3D11RenderTargetView>,
    size: [u32; 2],
    vertices: Buffer,
    indices: Buffer,
    screen: Buffer,
    pictures: HashMap<TextureId, Picture>,
    samplers: [Option<ID3D11SamplerState>; 2],
}

/// What a create call left in its out parameter.
fn made<T>(f: impl FnOnce(&mut Option<T>) -> Result<()>) -> Result<Option<T>> {
    let mut t = None;
    f(&mut t).map(|_| t)
}

fn bytes<T>(v: &[T]) -> &[u8] {
    unsafe { std::slice::from_raw_parts(v.as_ptr().cast(), std::mem::size_of_val(v)) }
}

impl Buffer {
    const fn new(bind: D3D11_BIND_FLAG) -> Self {
        Self { buffer: None, size: 0, bind }
    }

    /// The parts one after another.
    fn write<'a>(&mut self, device: &ID3D11Device, context: &ID3D11DeviceContext, len: usize, parts: impl Iterator<Item = &'a [u8]>) -> Result<()> {
        if len > self.size || self.buffer.is_none() {
            self.size = len.next_power_of_two().max(16);
            let desc = D3D11_BUFFER_DESC {
                ByteWidth: self.size as u32,
                Usage: D3D11_USAGE_DYNAMIC,
                BindFlags: self.bind.0 as u32,
                CPUAccessFlags: D3D11_CPU_ACCESS_WRITE.0 as u32,
                ..Default::default()
            };
            self.buffer = None;
            self.buffer = made(|b| unsafe { device.CreateBuffer(&desc, None, Some(b)) })?;
        }
        let buffer = self.buffer.as_ref().unwrap();
        let mut at = D3D11_MAPPED_SUBRESOURCE::default();
        unsafe {
            context.Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, Some(&mut at))?;
            let mut to = at.pData.cast::<u8>();
            let end = to.add(self.size);
            for p in parts {
                assert!(p.len() <= end.offset_from(to) as usize);
                to.copy_from_nonoverlapping(p.as_ptr(), p.len());
                to = to.add(p.len());
            }
            context.Unmap(buffer, 0);
        }
        Ok(())
    }
}

impl Gpu {
    pub fn new(window: HWND, size: [u32; 2]) -> Result<Self> {
        let (mut device, mut context) = (None, None);
        // All on this thread: the driver's own threads cost more than these few draws.
        let flags = D3D11_CREATE_DEVICE_SINGLETHREADED | D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS;
        let mut make = |kind| unsafe {
            D3D11CreateDevice(None, kind, HMODULE::default(), flags, None, D3D11_SDK_VERSION, Some(&mut device), None, Some(&mut context))
        };
        make(D3D_DRIVER_TYPE_HARDWARE).or_else(|_| make(D3D_DRIVER_TYPE_WARP))?;
        let (device, context) = (device.unwrap(), context.unwrap());
        let desc = DXGI_SWAP_CHAIN_DESC1 {
            Width: size[0].max(1),
            Height: size[1].max(1),
            Format: DXGI_FORMAT_R8G8B8A8_UNORM,
            SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
            BufferUsage: DXGI_USAGE_RENDER_TARGET_OUTPUT,
            BufferCount: 2,
            SwapEffect: DXGI_SWAP_EFFECT_FLIP_DISCARD,
            Flags: FLAGS.0 as u32,
            ..Default::default()
        };
        let swap: IDXGISwapChain2 = unsafe {
            let factory: IDXGIFactory2 = device.cast::<IDXGIDevice>()?.GetAdapter()?.GetParent()?;
            let swap = factory.CreateSwapChainForHwnd(&device, window, &desc, None, None)?;
            factory.MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER)?;
            swap.cast()?
        };
        let ready = unsafe {
            swap.SetMaximumFrameLatency(1)?;
            swap.GetFrameLatencyWaitableObject()
        };
        let mut gpu = Self {
            device,
            context,
            swap,
            ready,
            target: None,
            size,
            vertices: Buffer::new(D3D11_BIND_VERTEX_BUFFER),
            indices: Buffer::new(D3D11_BIND_INDEX_BUFFER),
            screen: Buffer::new(D3D11_BIND_CONSTANT_BUFFER),
            pictures: HashMap::new(),
            samplers: [None, None],
        };
        gpu.states()?;
        gpu.aim()?;
        Ok(gpu)
    }

    /// What stays set from frame to frame: the shaders, how the corners lie, blending.
    fn states(&mut self) -> Result<()> {
        const VS: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/vs.dxbc"));
        const PS: &[u8] = include_bytes!(concat!(env!("OUT_DIR"), "/ps.dxbc"));
        let part = |name, format, at| D3D11_INPUT_ELEMENT_DESC {
            SemanticName: name,
            Format: format,
            AlignedByteOffset: at,
            InputSlotClass: D3D11_INPUT_PER_VERTEX_DATA,
            ..Default::default()
        };
        let parts = [
            part(s!("POSITION"), DXGI_FORMAT_R32G32_FLOAT, std::mem::offset_of!(Vertex, pos) as u32),
            part(s!("UV"), DXGI_FORMAT_R32G32_FLOAT, std::mem::offset_of!(Vertex, uv) as u32),
            part(s!("COLOR"), DXGI_FORMAT_R8G8B8A8_UNORM, std::mem::offset_of!(Vertex, color) as u32),
        ];
        let mut blend = D3D11_BLEND_DESC::default();
        blend.RenderTarget[0] = D3D11_RENDER_TARGET_BLEND_DESC {
            BlendEnable: true.into(),
            SrcBlend: D3D11_BLEND_ONE,
            DestBlend: D3D11_BLEND_INV_SRC_ALPHA,
            BlendOp: D3D11_BLEND_OP_ADD,
            SrcBlendAlpha: D3D11_BLEND_ONE,
            DestBlendAlpha: D3D11_BLEND_INV_SRC_ALPHA,
            BlendOpAlpha: D3D11_BLEND_OP_ADD,
            RenderTargetWriteMask: D3D11_COLOR_WRITE_ENABLE_ALL.0 as u8,
        };
        let raster = D3D11_RASTERIZER_DESC {
            FillMode: D3D11_FILL_SOLID,
            CullMode: D3D11_CULL_NONE,
            ScissorEnable: true.into(),
            DepthClipEnable: true.into(),
            ..Default::default()
        };
        let sampler = |filter| D3D11_SAMPLER_DESC {
            Filter: filter,
            AddressU: D3D11_TEXTURE_ADDRESS_CLAMP,
            AddressV: D3D11_TEXTURE_ADDRESS_CLAMP,
            AddressW: D3D11_TEXTURE_ADDRESS_CLAMP,
            ComparisonFunc: D3D11_COMPARISON_NEVER,
            MaxLOD: f32::MAX,
            ..Default::default()
        };
        let (d, c) = (&self.device, &self.context);
        unsafe {
            let vs = made(|s| d.CreateVertexShader(VS, None, Some(s)))?;
            let ps = made(|s| d.CreatePixelShader(PS, None, Some(s)))?;
            let layout = made(|l| d.CreateInputLayout(&parts, VS, Some(l)))?;
            let blend = made(|b| d.CreateBlendState(&blend, Some(b)))?;
            let raster = made(|r| d.CreateRasterizerState(&raster, Some(r)))?;
            self.samplers = [
                made(|s| d.CreateSamplerState(&sampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR), Some(s)))?,
                made(|s| d.CreateSamplerState(&sampler(D3D11_FILTER_MIN_MAG_MIP_POINT), Some(s)))?,
            ];
            c.VSSetShader(&vs.unwrap(), None);
            c.PSSetShader(&ps.unwrap(), None);
            c.IASetInputLayout(&layout.unwrap());
            c.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            c.OMSetBlendState(&blend.unwrap(), None, u32::MAX);
            c.RSSetState(&raster.unwrap());
        }
        Ok(())
    }

    fn aim(&mut self) -> Result<()> {
        unsafe {
            let back: ID3D11Texture2D = self.swap.GetBuffer(0)?;
            self.target = made(|t| self.device.CreateRenderTargetView(&back, None, Some(t)))?;
        }
        Ok(())
    }

    pub fn resize(&mut self, size: [u32; 2]) -> Result<()> {
        if size == self.size || size.contains(&0) {
            return Ok(());
        }
        self.target = None;
        unsafe {
            self.context.OMSetRenderTargets(None, None);
            self.swap.ResizeBuffers(0, size[0], size[1], DXGI_FORMAT_UNKNOWN, FLAGS)?;
        }
        self.size = size;
        self.aim()
    }

    /// Until the screen takes another frame: before the input for it is read, so that it is the latest.
    pub fn wait(&self) {
        unsafe { WaitForSingleObject(self.ready, 100) };   // 100 ms: the screen may be off
    }

    fn picture(&mut self, id: TextureId, delta: &ImageDelta) -> Result<()> {
        let egui::ImageData::Color(image) = &delta.image;
        let [w, h] = image.resolution().map(|n| n as u32);
        if w == 0 || h == 0 {
            return Ok(());
        }
        let data = D3D11_SUBRESOURCE_DATA { pSysMem: image.pixels().as_ptr().cast(), SysMemPitch: w * 4, SysMemSlicePitch: 0 };
        if let Some([x, y]) = delta.pos {
            if let Some(p) = self.pictures.get(&id) {
                let part = D3D11_BOX { left: x as u32, top: y as u32, front: 0, right: x as u32 + w, bottom: y as u32 + h, back: 1 };
                unsafe { self.context.UpdateSubresource(&p.texture, 0, Some(&part), data.pSysMem, data.SysMemPitch, 0) };
            }
            return Ok(());
        }
        let desc = D3D11_TEXTURE2D_DESC {
            Width: w,
            Height: h,
            MipLevels: 1,
            ArraySize: 1,
            Format: DXGI_FORMAT_R8G8B8A8_UNORM,
            SampleDesc: DXGI_SAMPLE_DESC { Count: 1, Quality: 0 },
            Usage: D3D11_USAGE_DEFAULT,
            BindFlags: D3D11_BIND_SHADER_RESOURCE.0 as u32,
            ..Default::default()
        };
        unsafe {
            let texture = made(|t| self.device.CreateTexture2D(&desc, Some(&data), Some(t)))?.unwrap();
            let view = made(|v| self.device.CreateShaderResourceView(&texture, None, Some(v)))?.unwrap();
            self.pictures.insert(id, Picture { texture, view, nearest: delta.options.magnification == TextureFilter::Nearest });
        }
        Ok(())
    }

    /// A frame, shown. An error: the device is gone, and all of this has to be made again.
    pub fn draw(&mut self, clear: egui::Color32, scale: f32, primitives: &[ClippedPrimitive], textures: &TexturesDelta) -> Result<()> {
        for (id, deltas) in &textures.set {
            for delta in deltas {
                self.picture(*id, delta)?;
            }
        }
        let meshes = || primitives.iter().filter_map(|p| match &p.primitive {
            Primitive::Mesh(m) if !m.indices.is_empty() => Some((p.clip_rect, m)),
            _ => None,
        });
        let (nv, ni) = meshes().fold((0, 0), |n, (_, m)| (n.0 + size_of_val(&m.vertices[..]), n.1 + size_of_val(&m.indices[..])));
        let c = &self.context;
        let points = [self.size[0] as f32 / scale, self.size[1] as f32 / scale, 0.0, 0.0];
        self.screen.write(&self.device, c, 16, std::iter::once(bytes(&points)))?;
        self.vertices.write(&self.device, c, nv, meshes().map(|(_, m)| bytes(&m.vertices)))?;
        self.indices.write(&self.device, c, ni, meshes().map(|(_, m)| bytes(&m.indices)))?;
        let [w, h] = self.size.map(|n| n as f32);
        unsafe {
            c.OMSetRenderTargets(Some(&[self.target.clone()]), None);
            c.ClearRenderTargetView(self.target.as_ref().unwrap(), &clear.to_normalized_gamma_f32());
            c.RSSetViewports(Some(&[D3D11_VIEWPORT { Width: w, Height: h, MaxDepth: 1.0, ..Default::default() }]));
            c.IASetVertexBuffers(0, 1, Some(&self.vertices.buffer), Some(&(size_of::<Vertex>() as u32)), Some(&0));
            c.IASetIndexBuffer(self.indices.buffer.as_ref(), DXGI_FORMAT_R32_UINT, 0);
            c.VSSetConstantBuffers(0, Some(&[self.screen.buffer.clone()]));
            let (mut first, mut base) = (0, 0);
            for (clip, m) in meshes() {
                let edge = |v: f32, most: f32| (v * scale).round().clamp(0.0, most) as i32;
                let cut = RECT { left: edge(clip.min.x, w), top: edge(clip.min.y, h), right: edge(clip.max.x, w), bottom: edge(clip.max.y, h) };
                if cut.right > cut.left && cut.bottom > cut.top && let Some(p) = self.pictures.get(&m.texture_id) {
                    c.RSSetScissorRects(Some(&[cut]));
                    c.PSSetShaderResources(0, Some(&[Some(p.view.clone())]));
                    c.PSSetSamplers(0, Some(&[self.samplers[p.nearest as usize].clone()]));
                    c.DrawIndexed(m.indices.len() as u32, first, base);
                }
                first += m.indices.len() as u32;
                base += m.vertices.len() as i32;
            }
            self.swap.Present(1, DXGI_PRESENT(0)).ok()?;
        }
        for id in &textures.free {
            self.pictures.remove(id);
        }
        Ok(())
    }
}

impl Drop for Gpu {
    fn drop(&mut self) {
        self.target = None;
        unsafe {
            // The swap chain is gone only once this is done, and a window takes one at a time.
            self.context.ClearState();
            self.context.Flush();
            let _ = CloseHandle(self.ready);
        }
    }
}

/// The window, for the swap chain.
pub fn hwnd(handle: isize) -> HWND {
    HWND(handle as *mut c_void)
}
