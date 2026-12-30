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
    // The program's icon, as a .res file the linker takes.
    println!("cargo:rerun-if-changed=../../port/app.ico");
    let ico = fs::read("../../port/app.ico").unwrap();
    let word = |i: usize| u16::from_le_bytes([ico[i], ico[i + 1]]);
    let long = |i: usize| u32::from_le_bytes([ico[i], ico[i + 1], ico[i + 2], ico[i + 3]]) as usize;
    let mut res = Vec::new();
    let mut add = |kind: u16, id: u16, data: &[u8]| {
        for v in [data.len() as u32, 32, 0xFFFF | (kind as u32) << 16, 0xFFFF | (id as u32) << 16, 0, 0x1030, 0, 0] {
            res.extend_from_slice(&v.to_le_bytes());
        }
        res.extend_from_slice(data);
        res.resize(res.len().next_multiple_of(4), 0);
    };
    add(0, 0, &[]);
    let mut group = ico[..6].to_vec();
    for i in 1..=word(4) {
        let e = 6 + 16 * (i as usize - 1);
        add(3, i, &ico[long(e + 12)..][..long(e + 8)]);
        group.extend_from_slice(&ico[e..e + 12]);
        group.extend_from_slice(&i.to_le_bytes());
    }
    add(14, 1, &group);
    let file = Path::new(&out).join("icon.res");
    fs::write(&file, res).unwrap();
    println!("cargo:rustc-link-arg-bins={}", file.display());
    // The program lives in the game's folder, where a graphics mod may have put a dxgi.dll or d3d11.dll for the game:
    // Windows' own are taken (LOAD_LIBRARY_SEARCH_SYSTEM32).
    println!("cargo:rustc-link-arg-bins=/DEPENDENTLOADFLAG:0x800");
}
