# WhatsApp for Linux

A lightweight WhatsApp desktop app for Linux, built with Qt6 WebEngine (Chromium) and Rust.

## Features

- Official WhatsApp Web in a clean native window
- Password lock screen
- Tray icon with unread badge
- Desktop notifications with sender name and message
- Voice and video calls
- Settings with auto-lock timer
- Zoom with Ctrl + / Ctrl - / Ctrl 0
- External links open in your default browser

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
