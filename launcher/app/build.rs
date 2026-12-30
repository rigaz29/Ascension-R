//! The shaders, compiled by Windows' own compiler, and where the program's DLLs come from.
use std::{env, fs, path::Path};
use windows::Win32::Graphics::Direct3D::{Fxc::D3DCompile, ID3DBlob};
use windows::core::{PCSTR, s};

fn main() {
    println!("cargo:rerun-if-changed=src/ui.hlsl");
    let source = fs::read("src/ui.hlsl").unwrap();
    let out = env::var("OUT_DIR").unwrap();
    for (entry, target, file) in [(s!("vs"), s!("vs_4_0"), "vs.dxbc"), (s!("ps"), s!("ps_4_0"), "ps.dxbc")] {
        let (mut code, mut errors): (Option<ID3DBlob>, Option<ID3DBlob>) = (None, None);
        let done = unsafe {
            D3DCompile(source.as_ptr().cast(), source.len(), PCSTR::null(), None, None, entry, target, 0, 0, &mut code, Some(&mut errors))
        };
        let bytes = |b: &ID3DBlob| unsafe { std::slice::from_raw_parts(b.GetBufferPointer().cast::<u8>(), b.GetBufferSize()).to_vec() };
        if done.is_err() {
            panic!("ui.hlsl: {}", errors.map_or(String::new(), |e| String::from_utf8_lossy(&bytes(&e)).into_owned()));
        }
        fs::write(Path::new(&out).join(file), bytes(&code.unwrap())).unwrap();
    }
    // The program lives in the game's folder, where a graphics mod may have put a dxgi.dll or d3d11.dll for the game:
    // Windows' own are taken (LOAD_LIBRARY_SEARCH_SYSTEM32).
    println!("cargo:rustc-link-arg-bins=/DEPENDENTLOADFLAG:0x800");
}
