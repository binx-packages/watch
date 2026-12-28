//! The same work as speed.bx, with notify and notify-debouncer-full.
use notify::{EventKind, RecursiveMode, Watcher};
use std::{env, fs, io::Write, path::Path, sync::mpsc, thread::sleep, time::Duration, time::Instant};

fn change(file: &str) {
    fs::OpenOptions::new().append(true).open(file).unwrap().write_all(b"x").unwrap();
}

fn latency<T>(rx: &mpsc::Receiver<T>, file: &str) {
    sleep(Duration::from_millis(500));
    while rx.try_recv().is_ok() {}
    for _ in 0..100 {
        let from = Instant::now();
        change(file);
        rx.recv().unwrap();
        println!("{}", from.elapsed().as_micros());
        sleep(Duration::from_millis(20));
        while rx.try_recv().is_ok() {}
    }
}

fn main() {
    let args: Vec<String> = env::args().collect();
    let (mode, path) = (args[1].as_str(), Path::new(&args[2]));
    let from = Instant::now();
    if mode == "joined" || mode == "idle-joined" {
        let (tx, rx) = mpsc::channel();
        let mut d = notify_debouncer_full::new_debouncer(Duration::from_millis(50), None, tx).unwrap();
        d.watch(path, RecursiveMode::Recursive).unwrap();
        println!("start {}", from.elapsed().as_micros());
        if mode == "joined" {
            latency(&rx, &args[3]);
        } else {
            sleep(Duration::from_secs(args[3].parse().unwrap()));
        }
        return;
    }
    let (tx, rx) = mpsc::channel();
    let mut w = notify::recommended_watcher(tx).unwrap();
    w.watch(path, RecursiveMode::Recursive).unwrap();
    println!("start {}", from.elapsed().as_micros());
    match mode {
        "each" => latency(&rx, &args[3]),
        "idle" => sleep(Duration::from_secs(args[3].parse().unwrap())),
        _ => {
            let count: usize = args[3].parse().unwrap();
            sleep(Duration::from_millis(500));
            while rx.try_recv().is_ok() {}
            let begun = Instant::now();
            let top = path.to_owned();
            std::thread::spawn(move || {
                for i in 0..count {
                    fs::write(top.join(format!("burst{i}")), b"").unwrap();
                }
            });
            let mut seen = 0;
            while seen < count {
                // Some never come: then it says how many.
                let Ok(e) = rx.recv_timeout(Duration::from_secs(5)) else {
                    println!("lost {}", count - seen);
                    return;
                };
                let e = e.unwrap();
                if e.need_rescan() {
                    eprintln!("notify: look at everything again");
                }
                if matches!(e.kind, EventKind::Create(_)) {
                    seen += e.paths.iter().filter(|p| p.to_string_lossy().contains("/burst")).count();
                }
            }
            println!("{}", begun.elapsed().as_micros());
        }
    }
}
