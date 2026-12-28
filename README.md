# WhatsApp for Linux

A lightweight WhatsApp desktop app for Linux, built with Qt6 WebEngine (Chromium) and Rust.

## Features

- Password lock screen inside the app
- Privacy mode: while locked, notifications play sound only with no message text shown
- Auto-lock timer in settings
- Unread badge on the tray and dock icons
- Low memory usage
- Runs in the background from the tray

## Install

```bash
git clone https://github.com/ahmedashraf22100/whatsapp-desktop.git
cd whatsapp-desktop
chmod +x whatsapp-installer.sh
./whatsapp-installer.sh
```

The installer checks for the required libraries (Qt6 WebEngine and Rust build tools). If they are already installed it builds right away; if not, it downloads them first.

## Uninstall

```bash
./whatsapp-installer.sh --uninstall
```
