//! The checks of the game's folder put to the work of tests/test_game_find.py, which has a driver of the same words
//! around game_find.cpp. GAME_TWIN_LISTS: its two lists of files, a ; between.
use launcher_core::game::*;
use launcher_core::i18n::Texts;
use std::path::Path;

fn name(s: State) -> &'static str {
    ["none", "other_title", "incomplete", "no_elf", "other_build", "ok"][s as usize]
}
fn or_dash(s: &str) -> &str {
    if s.is_empty() { "-" } else { s }
}
fn path(p: &Path) -> String {
    or_dash(&p.to_string_lossy()).into()
}
fn out(tag: &str, g: &Info) {
    println!("{tag} {} {} {} {} 0", name(g.state), path(&g.dir), or_dash(&g.title_id), or_dash(&g.app_ver));
}

fn main() {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let (at, t) = (Path::new(&args[1]), Texts::new("en"));
    let mut f = Finder::default();
    if let Ok(l) = std::env::var("GAME_TWIN_LISTS") {
        let (a, b) = l.split_once(';').unwrap();
        let read = |p| std::fs::read_to_string(p).unwrap();
        f.lists = Lists::new(&read(a), &read(b), include_str!("../../../port/archive_tables.inc"));
    }
    let said = |g: &Info| if g.state == State::Incomplete { g.files_text(&t) } else { "-".into() };
    match args[0].as_str() {
        "probe" => out("probe", &f.probe(at, None)),
        "locate" => out("locate", &f.locate(at)),
        "files" => {
            let g = f.probe(at, None);
            println!("files {} {} {} {} {} {} {} {}\n{}", name(g.state), g.files, g.missing, g.wrong, g.bytes_missing,
                     or_dash(&g.first_missing), or_dash(&g.first_wrong), g.other_version as u8, said(&g));
        }
        "pair" => {
            let g = f.locate(at);
            println!("pair {} {} {} {} {}", name(g.state), g.lack as u8, or_dash(&g.app_ver), path(&g.dir), path(&g.update));
            if args.len() > 2 {
                let text = if g.state == State::Incomplete {
                    g.files_text(&t)
                } else {
                    [g.changed_text(&t), g.films_text(&t), "-".into()].into_iter().find(|s| !s.is_empty()).unwrap()
                };
                let first = if g.first_missing.is_empty() { &g.first_wrong } else { &g.first_missing };
                println!("{} {} {} {}\n{text}", g.files, g.missing, g.wrong, or_dash(first));
            }
        }
        "title" => println!("title {} {}", title_of(at).id, titles_text()),
        "link" => match link(at, Path::new(&args[2])) {
            Ok(()) => println!("link 1 "),
            Err((what, p)) => println!("link 0 {what}: {}", p.display()),
        },
        "target" => {
            let to = link_target(at);
            println!("target {} {}", to.is_some() as u8, to.map_or(String::new(), |p| p.display().to_string()));
        }
        a => panic!("{a}"),
    }
}
