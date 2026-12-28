# WhatsApp (Rust + Chromium)

- Rust shell: password lock screen, settings, feature registry.
- Chromium engine: Qt WebEngine (Chromium) via the local webapp binary —
  official WhatsApp Web, notifications, mic/camera, zoom Ctrl +/-/0,
  external links in Brave, downloads to ~/Downloads, X closes fully.
- Password: set by Ahmed on first run, salted iterated SHA-256 in
  ~/.config/whatsapp-rust/lock.hash (0600), never logged.
- Settings: ~/.config/whatsapp-rust/config.txt (key=value, extensible).
- Future features: add to src/features.rs + a config key + a module.
- Source: ~/Projects/whatsapp-rust on the laptop; binary ~/.local/bin/whatsapp-rust;
  desktop entry local.whatsapp.WhatsApp (icon: whatsapp).
- Whatsie untouched.
