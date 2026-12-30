//! The Multiplayer settings: what they take, and what stops the game from starting it (port/multiplayer.cpp).

use crate::options::Options;
use std::path::{Path, PathBuf};

/// The game's rule for an online ID.
pub fn name_ok(s: &str) -> bool {
    (3..=16).contains(&s.len())
        && s.starts_with(|c: char| c.is_ascii_alphabetic())
        && s.chars().all(|c| c.is_ascii_alphanumeric() || c == '-' || c == '_')
}

fn address_char(c: char) -> bool {
    c.is_ascii_alphanumeric() || c == '.' || c == '-'
}
pub fn address_ok(s: &str) -> bool {
    (1..=253).contains(&s.len()) && s.chars().all(address_char)
}
/// host\[:port\] items, a comma between.
pub fn nodes_ok(s: &str) -> bool {
    s.len() <= 253 && s.chars().all(|c| address_char(c) || c == ':' || c == ',')
}
fn title_char(c: char) -> bool {
    matches!(c, ' '..='~') && c != '"' && c != '\\'
}
pub fn title_ok(s: &str) -> bool {
    s.len() <= 24 && s.chars().all(title_char)
}

/// Whether a box typed into holds what its setting takes.
pub fn text_ok(key: &str, s: &str) -> bool {
    match key {
        "name" => name_ok(s),
        "nodes" => nodes_ok(s),
        "community_name" => title_ok(s),
        _ => address_ok(s),
    }
}

/// Whether a box takes a character.
pub fn text_char(key: &str, c: char) -> bool {
    match key {
        "name" => c.is_ascii_alphanumeric() || c == '-' || c == '_',
        "nodes" => address_char(c) || c == ':' || c == ',',
        "community_name" => title_char(c),
        _ => address_char(c),
    }
}

/// What an empty box shows.
pub fn example(key: &str) -> &'static str {
    match key {
        "name" => "Kratos",
        "nodes" => "node.example.org:36102",
        "community_name" => "Anna (Oslo)",
        _ => "192.168.1.20",
    }
}

/// The Python and mp_node.py the game runs: the Kit's, else a build tree's.
fn node(program: &Path) -> bool {
    let kit = program.join("kit");
    if kit.join("python\\python.exe").is_file() && kit.join("scripts\\mp_node.py").is_file() {
        return true;
    }
    if !program.join("..\\scripts\\mp_node.py").is_file() {
        return false;
    }
    let on_path = |p: std::ffi::OsString| std::env::split_paths(&p).any(|d| d.join("python.exe").is_file());
    let given = std::env::var_os("GOWA_PYTHON").filter(|v| !v.is_empty()).map(PathBuf::from);
    given.map_or_else(
        || program.join("..\\..\\.venv\\Scripts\\python.exe").is_file() || std::env::var_os("PATH").is_some_and(on_path),
        |p| p.is_file(),
    )
}

/// What stops multiplayer from starting with these settings, said before Play.
pub fn problem(o: &Options, program: &Path) -> Option<&'static str> {
    let of = |key| o.find("online", key).map_or("", |o| o.cur.as_str());
    let mode = of("mode").to_ascii_lowercase();
    if !["host", "join", "auto"].contains(&mode.as_str()) {
        None
    } else if !name_ok(of("name")) {
        Some("Multiplayer: set your online ID first")
    } else if mode == "join" && !address_ok(of("server")) {
        Some("Multiplayer: set the host's address first")
    } else if mode == "auto" && !nodes_ok(of("nodes")) {
        Some("Multiplayer: the community nodes are not host:port")
    } else if !node(program) {
        Some("Multiplayer needs the Kit's Python")
    } else {
        None
    }
}

/// This PC's IPv4 addresses other players could reach, each with its network's name: "192.168.1.20 (Wi-Fi)".
pub fn lan() -> String {
    use windows::Win32::NetworkManagement::IpHelper::*;
    use windows::Win32::NetworkManagement::Ndis::IfOperStatusUp;
    use windows::Win32::Networking::WinSock::{AF_INET, SOCKADDR_IN};
    let mut buf = vec![0u64; 2048];
    let flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    let mut found = Vec::new();
    unsafe {
        let mut done = false;
        for _ in 0..3 {
            let mut size = buf.len() as u32 * 8;
            done = GetAdaptersAddresses(AF_INET.0 as u32, flags, None, Some(buf.as_mut_ptr().cast()), &mut size) == 0;
            if done {
                break;
            }
            buf.resize(size as usize / 8 + 1, 0);
        }
        let mut next: *const IP_ADAPTER_ADDRESSES_LH = if done { buf.as_ptr().cast() } else { std::ptr::null() };
        while let Some(a) = next.as_ref() {
            next = a.Next;
            if a.OperStatus != IfOperStatusUp || a.IfType == IF_TYPE_SOFTWARE_LOOPBACK {
                continue;
            }
            let mut one = a.FirstUnicastAddress;
            while let Some(u) = one.as_ref() {
                one = u.Next;
                let Some(at) = u.Address.lpSockaddr.as_ref().filter(|s| s.sa_family == AF_INET) else { continue };
                let ip = std::net::Ipv4Addr::from((*std::ptr::from_ref(at).cast::<SOCKADDR_IN>()).sin_addr);
                if !ip.is_loopback() && !ip.is_link_local() {
                    let name = a.FriendlyName.to_string().unwrap_or_default();
                    found.push(if name.is_empty() { ip.to_string() } else { format!("{ip} ({name})") });
                }
            }
        }
    }
    found.truncate(4);
    found.join(", ")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn what_the_boxes_take() {
        assert!(name_ok("Kratos") && name_ok("a-1") && name_ok("a_1"));
        assert!(!name_ok("ab") && !name_ok("1abc") && !name_ok("a b c") && !name_ok("abcdefghijklmnopq") && !name_ok(""));
        assert!(address_ok("192.168.1.20") && address_ok("my-host.example") && !address_ok("") && !address_ok("a:1"));
        assert!(nodes_ok("") && nodes_ok("a.example:36102,b") && !nodes_ok("a b"));
        assert!(title_ok("Anna (Oslo)") && !title_ok("a\"b") && !title_ok("a\\b") && !title_ok("\u{e9}"));
    }

    #[test]
    fn play_says_what_multiplayer_lacks() {
        let mut o = Options::default();
        let nowhere = Path::new("C:\\no such folder");
        let mut with = |pairs: &[(&str, &str)]| {
            for (k, v) in pairs {
                o.find_mut("online", k).unwrap().cur = v.to_string();
            }
            problem(&o, nowhere)
        };
        assert_eq!(with(&[("mode", "off"), ("name", "")]), None);
        assert_eq!(with(&[("mode", "auto")]), Some("Multiplayer: set your online ID first"));
        assert_eq!(with(&[("name", "Kratos"), ("nodes", "a b")]), Some("Multiplayer: the community nodes are not host:port"));
        assert_eq!(with(&[("mode", "join"), ("server", "")]), Some("Multiplayer: set the host's address first"));
        assert_eq!(with(&[("server", "10.0.0.2")]), Some("Multiplayer needs the Kit's Python"));
    }
}
