//! WhatsApp desktop for Ahmed.
//! Rust entry point + password helper. The single app window (lock
//! screen inside the same window, then WhatsApp Web, tray background,
//! notifications) is the Qt WebEngine/Chromium app in app/main.cpp,
//! launched from here. Password is read from stdin only, never argv,
//! never stored or logged; only a salted iterated hash is kept.

mod config;
mod features;
mod lock;

use std::io::Read;
use std::os::unix::process::CommandExt;
use std::process::{exit, Command};

fn read_password_stdin() -> String {
    let mut s = String::new();
    let _ = std::io::stdin().read_to_string(&mut s);
    s.trim_end_matches(['\n', '\r']).to_string()
}

fn main() {
    let arg = std::env::args().nth(1).unwrap_or_default();
    match arg.as_str() {
        "is-set" => exit(if lock::is_set() { 0 } else { 1 }),
        "verify" => exit(if lock::verify(&read_password_stdin()) { 0 } else { 1 }),
        "remove" => exit(if lock::remove_password(&read_password_stdin()) { 0 } else { 1 }),
        "set" => {
            let pw = read_password_stdin();
            if pw.len() < 4 {
                exit(2);
            }
            exit(if lock::set_password(&pw).is_ok() { 0 } else { 1 });
        }
        _ => {}
    }
    let _ = features::FEATURES.len();
    let _cfg = config::Config::load();
    let home = std::env::var("HOME").unwrap_or_else(|_| "/home/ahmed".into());
    let app = format!("{home}/.local/bin/whatsapp-app");
    let err = Command::new(&app).exec();
    eprintln!("whatsapp-rust: cannot launch {app}: {err}");
    exit(1);
}
