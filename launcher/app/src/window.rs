//! The window: winit's events to egui, egui's frames to the screen, and nothing at all while nothing moves.

use crate::gpu::{Gpu, hwnd};
use egui::{Context, Ui, ViewportBuilder, ViewportId, ViewportInfo};
use egui_winit::accesskit_winit;
use egui_winit::winit::application::ApplicationHandler;
use egui_winit::winit::dpi::PhysicalPosition;
use egui_winit::winit::event::WindowEvent;
use egui_winit::winit::event_loop::{ActiveEventLoop, ControlFlow, EventLoop, EventLoopProxy};
use egui_winit::winit::raw_window_handle::{HasWindowHandle, RawWindowHandle};
use egui_winit::winit::platform::windows::{EventLoopBuilderExtWindows, IconExtWindows};
use egui_winit::winit::window::{Icon, Window, WindowId};
use std::cell::OnceCell;
use std::rc::Rc;
use std::sync::atomic::{AtomicBool, AtomicU32, Ordering::Relaxed};
use std::time::{Duration, Instant};
use windows::Win32::Foundation::HWND;
use windows::Win32::Graphics::Dwm::{DWMWINDOWATTRIBUTE, DwmSetWindowAttribute};
use windows::Win32::UI::Input::KeyboardAndMouse::*;
use windows::Win32::UI::WindowsAndMessaging::{
    MSG, WM_KEYDOWN, WM_LBUTTONDOWN, WM_MBUTTONDOWN, WM_RBUTTONDOWN, WM_SYSKEYDOWN, WM_XBUTTONDOWN,
};

/// A key or a mouse button wanted by its Windows code, not by what egui makes of it: the next one pressed is kept from
/// the window, for [`caught`].
static CATCH: AtomicBool = AtomicBool::new(false);
static CAUGHT: AtomicU32 = AtomicU32::new(0);

pub fn catch(on: bool) {
    CAUGHT.store(0, Relaxed);
    CATCH.store(on, Relaxed);
}
pub fn caught() -> Option<u8> {
    match CAUGHT.swap(0, Relaxed) {
        0 => None,
        vk => Some(vk as u8),
    }
}

/// The Windows code of what a message says was pressed, the left and the right Shift and Ctrl told apart. Alt is the
/// window's own.
fn pressed(m: &MSG) -> Option<u32> {
    let high = (m.wParam.0 >> 16) as u32 & 0xFFFF;
    Some(match m.message {
        WM_LBUTTONDOWN => VK_LBUTTON.0,
        WM_RBUTTONDOWN => VK_RBUTTON.0,
        WM_MBUTTONDOWN => VK_MBUTTON.0,
        WM_XBUTTONDOWN => if high == 1 { VK_XBUTTON1.0 } else { VK_XBUTTON2.0 },
        WM_KEYDOWN | WM_SYSKEYDOWN => match VIRTUAL_KEY(m.wParam.0 as u16) {
            VK_MENU => return None,
            VK_SHIFT => unsafe { MapVirtualKeyW((m.lParam.0 >> 16) as u32 & 0xFF, MAPVK_VSC_TO_VK_EX) as u16 },
            VK_CONTROL => if m.lParam.0 & (1 << 24) != 0 { VK_RCONTROL.0 } else { VK_LCONTROL.0 },
            vk => vk.0,
        },
        _ => return None,
    } as u32)
}

pub fn wide(s: &std::ffi::OsStr) -> Vec<u16> {
    use std::os::windows::ffi::OsStrExt;
    s.encode_wide().chain([0]).collect()
}

/// The title bar in the window's own colours: Windows 11; Windows 10 has a dark one.
fn dark_caption(window: HWND) {
    let set = |what: i32, v: u32| unsafe {
        let _ = DwmSetWindowAttribute(window, DWMWINDOWATTRIBUTE(what), (&raw const v).cast(), 4);
    };
    set(20, 1);
    for (what, c) in [(34, crate::theme::LINE), (35, crate::theme::SIDE), (36, crate::theme::TEXT2)] {
        set(what, c.r() as u32 | (c.g() as u32) << 8 | (c.b() as u32) << 16);
    }
}

pub trait App {
    /// Fonts and colours, into a context made anew: at the start, and when the graphics card was reset.
    fn dress(&mut self, ctx: &Context);
    fn ui(&mut self, ui: &mut Ui);
    /// A frame was shown: since the one before it, and the work in it, in milliseconds.
    fn shown(&mut self, _since: f32, _work: f32) {}
    /// Whether the window is to close.
    fn done(&self) -> bool {
        false
    }
    fn end(&mut self) {}
}

enum Wake {
    Repaint(Instant),
    Access(accesskit_winit::Event),
}
impl From<accesskit_winit::Event> for Wake {
    fn from(e: accesskit_winit::Event) -> Self {
        Self::Access(e)
    }
}

struct Shown {
    window: Window,
    ctx: Context,
    input: egui_winit::State,
    info: ViewportInfo,
    gpu: Gpu,
    visible: bool,
}

struct Shell<A> {
    app: A,
    builder: ViewportBuilder,
    proxy: EventLoopProxy<Wake>,
    shown: Option<Shown>,
    /// When the next frame is due though nothing happens.
    next: Option<Instant>,
    last: Instant,
}

type Fault = Box<dyn std::error::Error>;

pub fn run(builder: ViewportBuilder, app: impl App) -> Result<(), Fault> {
    let wake = Rc::new(OnceCell::<EventLoopProxy<Wake>>::new());
    let waker = wake.clone();
    let events = EventLoop::<Wake>::with_user_event().with_msg_hook(move |m| {
        // SAFETY: winit gives the message it is about to dispatch.
        let key = if CATCH.load(Relaxed) { pressed(unsafe { &*m.cast::<MSG>() }) } else { None };
        if let Some(vk) = key {
            CATCH.store(false, Relaxed);
            CAUGHT.store(vk, Relaxed);
            if let Some(w) = waker.get() {
                let _ = w.send_event(Wake::Repaint(Instant::now()));
            }
        }
        key.is_some()
    }).build()?;
    let proxy = events.create_proxy();
    let _ = wake.set(proxy.clone());
    events.run_app(&mut Shell { app, builder, proxy, shown: None, next: None, last: Instant::now() })?;
    Ok(())
}

impl<A: App> Shell<A> {
    fn context(&mut self) -> Context {
        let ctx = Context::default();
        ctx.set_font_providers(vec![std::sync::Arc::new(egui_system_font_provider::SystemFontProvider::new())]);
        let proxy = self.proxy.clone();
        ctx.set_request_repaint_callback(move |r| {
            if let Some(at) = Instant::now().checked_add(r.delay) {
                let _ = proxy.send_event(Wake::Repaint(at));
            }
        });
        self.app.dress(&ctx);
        ctx
    }

    fn open(&mut self, events: &ActiveEventLoop) -> Result<Shown, Fault> {
        let ctx = self.context();
        // Not visible until its first frame is there: no white window, and AccessKit asks for it.
        let window = egui_winit::create_window(&ctx, events, &self.builder.clone().with_visible(false))?;
        if let RawWindowHandle::Win32(h) = window.window_handle()?.as_raw() {
            dark_caption(hwnd(h.hwnd.get()));
        }
        window.set_window_icon(Icon::from_resource(1, None).ok());
        if let Some(m) = window.current_monitor() {
            let (at, all, own) = (m.position(), m.size(), window.outer_size());
            let middle = |at: i32, all: u32, own: u32| at + (all as i32 - own as i32).max(0) / 2;
            window.set_outer_position(PhysicalPosition::new(middle(at.x, all.width, own.width), middle(at.y, all.height, own.height)));
        }
        let gpu = gpu(&window)?;
        let mut input = input(&ctx, &window);
        input.init_accesskit(events, &window, self.proxy.clone());
        Ok(Shown { window, ctx, input, info: ViewportInfo::default(), gpu, visible: false })
    }

    fn frame(&mut self) -> Result<(), Fault> {
        let Some(s) = &mut self.shown else { return Ok(()) };
        if s.visible && s.window.is_minimized() == Some(true) {
            return Ok(());
        }
        s.gpu.wait();
        let start = Instant::now();
        egui_winit::update_viewport_info(&mut s.info, &s.ctx, &s.window, false);
        s.input.egui_input_mut().viewports.insert(ViewportId::ROOT, s.info.clone());
        let raw = s.input.take_egui_input(&s.window);
        let out = s.ctx.run_ui(raw, |ui| self.app.ui(ui));
        s.input.handle_platform_output(&s.window, out.platform_output);
        let scale = out.pixels_per_point;
        let triangles = s.ctx.tessellate(out.shapes, scale);
        let drawn = s.gpu.draw(crate::theme::BG, scale, &triangles, &out.textures_delta);
        self.app.shown((start - self.last).as_secs_f32() * 1000.0, start.elapsed().as_secs_f32() * 1000.0);
        self.last = start;
        if !s.visible {
            s.visible = true;
            s.window.set_visible(true);
        }
        if let Some(v) = out.viewport_output.get(&ViewportId::ROOT) {
            self.next = Instant::now().checked_add(v.repaint_delay);
            if v.repaint_delay.is_zero() {
                s.window.request_redraw();
            }
            let commands = v.commands.clone();
            egui_winit::process_viewport_commands(&s.ctx, &mut s.info, commands, &s.window, &mut Vec::new());
        }
        if let Err(e) = drawn {
            // The graphics card was reset: egui sends its textures once, so its context is made anew with the device.
            eprintln!("the graphics device is gone ({e}): making it anew");
            let ctx = self.context();
            let Some(old) = self.shown.take() else { return Ok(()) };
            let Shown { window, gpu: gone, .. } = old;
            drop(gone);
            let (gpu, input) = (gpu(&window)?, input(&ctx, &window));
            window.request_redraw();
            self.shown = Some(Shown { window, ctx, input, info: ViewportInfo::default(), gpu, visible: true });
        }
        Ok(())
    }
}

fn gpu(window: &Window) -> Result<Gpu, Fault> {
    let RawWindowHandle::Win32(h) = window.window_handle()?.as_raw() else { return Err("not a Windows window".into()) };
    Ok(Gpu::new(hwnd(h.hwnd.get()), window.inner_size().into())?)
}

fn input(ctx: &Context, window: &Window) -> egui_winit::State {
    egui_winit::State::new(ctx.clone(), ViewportId::ROOT, window, Some(window.scale_factor() as f32), window.theme(), Some(8192))
}

impl<A: App> ApplicationHandler<Wake> for Shell<A> {
    fn resumed(&mut self, events: &ActiveEventLoop) {
        if self.shown.is_some() {
            return;
        }
        match self.open(events) {
            // Drawn here: a window that is not visible yet gets no redraw events.
            Ok(s) => self.shown = Some(s),
            Err(e) => {
                eprintln!("no window: {e}");
                events.exit();
            }
        }
        if let Err(e) = self.frame() {
            eprintln!("{e}");
            events.exit();
        }
    }

    fn window_event(&mut self, events: &ActiveEventLoop, _: WindowId, event: WindowEvent) {
        match &event {
            WindowEvent::CloseRequested => return events.exit(),
            WindowEvent::RedrawRequested => {
                if let Err(e) = self.frame() {
                    eprintln!("{e}");
                    events.exit();
                }
                return;
            }
            _ => {}
        }
        let Some(s) = &mut self.shown else { return };
        if let WindowEvent::Resized(size) = event {
            // An error here comes again in the frame, which sees to it.
            let _ = s.gpu.resize(size.into());
        }
        if s.input.on_window_event(&s.window, &event).repaint {
            s.window.request_redraw();
        }
    }

    fn user_event(&mut self, _: &ActiveEventLoop, wake: Wake) {
        match wake {
            Wake::Repaint(at) => self.next = Some(self.next.map_or(at, |n| n.min(at))),
            Wake::Access(e) => {
                let Some(s) = &mut self.shown else { return };
                match e.window_event {
                    accesskit_winit::WindowEvent::InitialTreeRequested => s.ctx.enable_accesskit(),
                    accesskit_winit::WindowEvent::ActionRequested(r) => s.input.on_accesskit_action_request(r),
                    accesskit_winit::WindowEvent::AccessibilityDeactivated => s.ctx.disable_accesskit(),
                }
                s.window.request_redraw();
            }
        }
    }

    fn about_to_wait(&mut self, events: &ActiveEventLoop) {
        if self.app.done() {
            return events.exit();
        }
        let flow = match self.next {
            Some(at) if at <= Instant::now() + Duration::from_millis(1) => {
                self.next = None;
                if let Some(s) = &self.shown {
                    s.window.request_redraw();
                }
                ControlFlow::Wait
            }
            Some(at) => ControlFlow::WaitUntil(at),
            None => ControlFlow::Wait,
        };
        events.set_control_flow(flow);
    }

    fn exiting(&mut self, _: &ActiveEventLoop) {
        self.app.end();
    }
}
