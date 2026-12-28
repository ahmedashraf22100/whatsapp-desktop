//! Extensible settings: simple key=value file, unknown keys preserved
//! in spirit — add new features by adding keys here, no format change.

use std::collections::HashMap;
use std::fs;
use std::path::PathBuf;

#[derive(Debug, Clone)]
pub struct Config {
    pub values: HashMap<String, String>,
}

impl Default for Config {
    fn default() -> Self {
        let mut values = HashMap::new();
        // Feature switches (future features land here first).
        values.insert("tray".into(), "true".into());
        values.insert("notifications".into(), "true".into());
        values.insert("unread_badge".into(), "true".into());
        values.insert("low_ram_mode".into(), "true".into());
        values.insert("zoom".into(), "true".into());
        values.insert("external_links_brave".into(), "true".into());
        values.insert("lock_on_open".into(), "true".into());
        values.insert("start_url".into(), "https://web.whatsapp.com/".into());
        Self { values }
    }
}

pub fn config_file() -> PathBuf {
    let home = std::env::var("HOME").unwrap_or_else(|_| "/home/ahmed".into());
    PathBuf::from(home).join(".config/whatsapp-rust/config.txt")
}

impl Config {
    pub fn load() -> Self {
        let mut cfg = Config::default();
        if let Ok(text) = fs::read_to_string(config_file()) {
            for line in text.lines() {
                let line = line.trim();
                if line.is_empty() || line.starts_with('#') {
                    continue;
                }
                if let Some((k, v)) = line.split_once('=') {
                    cfg.values.insert(k.trim().into(), v.trim().into());
                }
            }
        } else {
            cfg.save();
        }
        cfg
    }

    pub fn save(&self) {
        let path = config_file();
        if let Some(dir) = path.parent() {
            let _ = fs::create_dir_all(dir);
        }
        let mut keys: Vec<&String> = self.values.keys().collect();
        keys.sort();
        let text: String = keys
            .iter()
            .map(|k| format!("{}={}\n", k, self.values[*k]))
            .collect();
        let _ = fs::write(path, text);
    }

    pub fn get_bool(&self, key: &str, fallback: bool) -> bool {
        self.values
            .get(key)
            .map(|v| v == "true")
            .unwrap_or(fallback)
    }

    pub fn get(&self, key: &str, fallback: &str) -> String {
        self.values.get(key).cloned().unwrap_or_else(|| fallback.into())
    }
}
