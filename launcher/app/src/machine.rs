//! What this PC has, looked at on threads of their own: the game's files, the graphics cards, the controllers.

use crate::window::wide;
use egui::Context;
use launcher_core::ready::{Gpu, Ready, check};
use launcher_core::settings::Settings;
use std::ffi::{CStr, c_char, c_int, c_void};
use std::path::{Path, PathBuf};
use std::sync::mpsc::{Receiver, RecvTimeoutError, Sender, channel};
use std::thread::spawn;
use std::time::Duration;
use windows::Win32::Foundation::HMODULE;
use windows::Win32::Graphics::Dxgi::*;
use windows::Win32::System::LibraryLoader::*;
use windows::Win32::UI::Input::XboxController::{XINPUT_STATE, XInputGetState};
use windows::core::{PCSTR, PCWSTR, s};

pub enum News {
    Ready(Box<Ready>),
    Gpus(Vec<Gpu>),
    Pads(usize, String),
}

/// Starts the looks. What they see comes over the first end; the second takes the Controller API when it changes.
pub fn look(ctx: &Context, settings: Settings, program: PathBuf, api: String) -> (Receiver<News>, Sender<String>) {
    let (tell, news) = channel();
    let (choose, chosen) = channel();
    let say = |c: &Context, t: &Sender<News>, n: News| t.send(n).inspect(|_| c.request_repaint()).is_ok();
    let (t, c, p) = (tell.clone(), ctx.clone(), program.clone());
    spawn(move || say(&c, &t, News::Ready(Box::new(check(&settings, &p)))));
    let (t, c) = (tell.clone(), ctx.clone());
    spawn(move || say(&c, &t, News::Gpus(gpus())));
    let c = ctx.clone();
    spawn(move || {
        let (mut api, mut sdl, mut last) = (api, None, None);
        loop {
            let now = pads(&api, &program, &mut sdl);
            if last.as_ref() != Some(&now) && !say(&c, &tell, News::Pads(now.0, now.1.clone())) {
                return;
            }
            last = Some(now);
            match chosen.recv_timeout(Duration::from_secs(2)) {
                Ok(a) => api = a,
                Err(RecvTimeoutError::Timeout) => {}
                Err(RecvTimeoutError::Disconnected) => return,
            }
        }
    });
    (news, choose)
}

/// The card Windows calls fast, and the one it calls low-power where that is another: what the game asks for too.
fn gpus() -> Vec<Gpu> {
    let first = |f: &IDXGIFactory6, wish| unsafe {
        (0..).map_while(|i| f.EnumAdapterByGpuPreference::<IDXGIAdapter1>(i, wish).ok()?.GetDesc1().ok())
            .find(|d| d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE.0 as u32 == 0)
    };
    let Ok(f) = (unsafe { CreateDXGIFactory1::<IDXGIFactory6>() }) else { return Vec::new() };
    let fast = first(&f, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE);
    let low = first(&f, DXGI_GPU_PREFERENCE_MINIMUM_POWER);
    let other = low.filter(|l| fast.as_ref().is_some_and(|f| f.AdapterLuid != l.AdapterLuid));
    fast.into_iter().chain(other).map(|d| {
        let end = d.Description.iter().position(|&c| c == 0).unwrap_or(d.Description.len());
        Gpu { name: String::from_utf16_lossy(&d.Description[..end]), vendor: d.VendorId }
    }).collect()
}

/// The controllers as the game would read them (ps3_pad_host_describe): how many, and the first one's name.
fn pads(api: &str, program: &Path, sdl: &mut Option<Option<Sdl>>) -> (usize, String) {
    let is = |v: &str| api.eq_ignore_ascii_case(v);
    let (mut count, mut name) = (0, String::new());
    if !is("sdl3") {
        let mut state = XINPUT_STATE::default();
        count = (0..4).filter(|&i| unsafe { XInputGetState(i, &mut state) } == 0).count();
        if count > 0 {
            name = "XInput controller".into();
        }
    }
    if !is("xinput") && let Some(sdl) = sdl.get_or_insert_with(|| Sdl::load(program)) {
        let mut named = false;
        for (path, n) in sdl.pads() {
            let xinput = path.starts_with("XInput#") || path.to_ascii_uppercase().contains("IG_");
            if !is("sdl3") && xinput {
                // Counted above; SDL3 knows its name.
                if count > 0 && !named && let Some(n) = n {
                    (name, named) = (format!("{n} (XInput)"), true);
                }
                continue;
            }
            if count == 0 {
                (name, named) = (format!("{} (SDL3)", n.as_deref().unwrap_or("Controller")), true);
            }
            count += 1;
        }
    }
    (count, name)
}

/// The program's own SDL3.dll, for the controllers XInput does not read.
struct Sdl {
    update: unsafe extern "C" fn(),
    list: unsafe extern "C" fn(*mut c_int) -> *mut u32,
    free: unsafe extern "C" fn(*mut c_void),
    path: unsafe extern "C" fn(u32) -> *const c_char,
    name: unsafe extern "C" fn(u32) -> *const c_char,
}

impl Sdl {
    fn load(program: &Path) -> Option<Self> {
        const GAMEPAD: u32 = 0x2000;
        let file = wide(program.join("SDL3.dll").as_os_str());
        // SAFETY: the types are those of SDL 3's own headers.
        unsafe {
            let dll: HMODULE = LoadLibraryExW(PCWSTR(file.as_ptr()), None, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32).ok()?;
            let of = |n: PCSTR| GetProcAddress(dll, n);
            let hint: unsafe extern "C" fn(*const u8, *const u8) -> bool = std::mem::transmute(of(s!("SDL_SetHint"))?);
            let start: unsafe extern "C" fn(u32) -> bool = std::mem::transmute(of(s!("SDL_InitSubSystem"))?);
            let me = Self {
                update: std::mem::transmute(of(s!("SDL_UpdateGamepads"))?),
                list: std::mem::transmute(of(s!("SDL_GetGamepads"))?),
                free: std::mem::transmute(of(s!("SDL_free"))?),
                path: std::mem::transmute(of(s!("SDL_GetGamepadPathForID"))?),
                name: std::mem::transmute(of(s!("SDL_GetGamepadNameForID"))?),
            };
            // As cellPad.c has them: XInput's controllers stay XInput's.
            for (n, v) in [(s!("SDL_JOYSTICK_RAWINPUT"), s!("0")), (s!("SDL_JOYSTICK_WGI"), s!("0")),
                           (s!("SDL_JOYSTICK_GAMEINPUT"), s!("0")), (s!("SDL_JOYSTICK_HIDAPI_XBOX"), s!("0")),
                           (s!("SDL_XINPUT_ENABLED"), s!("1")), (s!("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS"), s!("1"))] {
                hint(n.0, v.0);
            }
            start(GAMEPAD).then_some(me)
        }
    }

    fn pads(&self) -> Vec<(String, Option<String>)> {
        // SAFETY: SDL gives a list of `n` ids, ours to free, and texts that stay until the next update.
        unsafe {
            let text = |p: *const c_char| (!p.is_null()).then(|| CStr::from_ptr(p).to_string_lossy().into_owned());
            (self.update)();
            let mut n = 0;
            let ids = (self.list)(&mut n);
            if ids.is_null() {
                return Vec::new();
            }
            let all = (0..n as usize).map(|i| *ids.add(i));
            let all = all.map(|id| (text((self.path)(id)).unwrap_or_default(), text((self.name)(id)))).collect();
            (self.free)(ids.cast());
            all
        }
    }
}
