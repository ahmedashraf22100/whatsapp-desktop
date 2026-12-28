#!/usr/bin/env bash
# Builds a single self-contained universal Linux installer: whatsapp-installer.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="$ROOT/whatsapp-installer.sh"
TMP_TAR="$(mktemp)"
trap 'rm -f "$TMP_TAR"' EXIT

tar -czf "$TMP_TAR" -C "$ROOT" \
  Cargo.toml Cargo.lock \
  src/main.rs src/lock.rs src/config.rs src/features.rs \
  app/whatsapp-app.pro app/main.cpp \
  app/wa_features.h app/wa_badge.h app/wa_notifications.h app/wa_settings.h \
  app/whatsapp-icon.svg app/whatsapp-icon.png

cat > "$OUT" << 'INSTALLER_HEADER'
#!/usr/bin/env bash
# Universal Linux Self-Contained Installer for WhatsApp Desktop (Qt6 WebEngine + Rust)
# Usage:
#   ./whatsapp-installer.sh             # Install or update
#   ./whatsapp-installer.sh --uninstall # Remove binaries, icons, and launcher
set -euo pipefail

APP_ID="local.whatsapp.WhatsApp"

if [[ "${1:-}" == "--uninstall" ]]; then
  echo "Uninstalling WhatsApp Desktop..."
  pkill -x whatsapp-app 2>/dev/null || true
  rm -f "$HOME/.local/bin/whatsapp-app" "$HOME/.local/bin/whatsapp-rust"
  rm -f "$HOME/.local/share/applications/${APP_ID}.desktop"
  rm -f "$HOME/.config/autostart/${APP_ID}.desktop"
  find "$HOME/.local/share/icons/hicolor" -name "local-whatsapp.*" -delete 2>/dev/null || true
  gtk-update-icon-cache -f -t "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
  update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true
  echo "Done. (Your session data in ~/.local/share/${APP_ID} was kept.)"
  exit 0
fi

find_qmake6() {
  for bin in qmake6 qmake-qt6 /usr/lib/qt6/bin/qmake /usr/lib64/qt6/bin/qmake; do
    if command -v "$bin" >/dev/null 2>&1 || [[ -x "$bin" ]]; then
      echo "$bin"
      return 0
    fi
  done
  return 1
}

install_deps() {
  echo "==> Checking dependencies..."
  local need_build=0
  find_qmake6 >/dev/null 2>&1 || need_build=1
  command -v g++ >/dev/null 2>&1 || need_build=1
  command -v make >/dev/null 2>&1 || need_build=1
  command -v cargo >/dev/null 2>&1 || need_build=1

  if [[ "$need_build" -eq 0 ]]; then
    echo "==> All build tools found."
    return 0
  fi

  echo "==> Installing missing Qt6 WebEngine / Rust build dependencies..."
  if command -v pacman >/dev/null 2>&1; then
    sudo pacman -S --needed --noconfirm base-devel qt6-base qt6-webengine rust librsvg xdg-utils
  elif command -v apt-get >/dev/null 2>&1; then
    sudo apt-get update
    sudo apt-get install -y build-essential qmake6 qt6-base-dev qt6-webengine-dev \
      libqt6webenginewidgets6 libqt6dbus6 cargo rustc librsvg2-bin xdg-utils
  elif command -v dnf >/dev/null 2>&1; then
    sudo dnf install -y gcc-c++ make qt6-qtbase-devel qt6-qtwebengine-devel \
      cargo rust librsvg2-tools xdg-utils
  elif command -v zypper >/dev/null 2>&1; then
    sudo zypper --non-interactive install gcc-c++ make qt6-base-devel qt6-webengine-devel \
      cargo rust rsvg-convert xdg-utils
  else
    echo "ERROR: Unsupported package manager. Please install Qt6 WebEngine dev packages, g++, make, and Rust (cargo)." >&2
    exit 1
  fi
}

install_deps
QMAKE6="$(find_qmake6)"

WORKDIR="$(mktemp -d)"
trap 'rm -rf "$WORKDIR"' EXIT

echo "==> Extracting source bundle..."
ARCHIVE_LINE=$(awk '/^__ARCHIVE_BELOW__$/ {print NR + 1; exit 0;}' "$0")
tail -n +"$ARCHIVE_LINE" "$0" | base64 -d | tar -xzf - -C "$WORKDIR"

echo "==> Building Rust helper..."
(cd "$WORKDIR" && cargo build --release)

echo "==> Building Qt6 WebEngine app..."
(cd "$WORKDIR/app" && "$QMAKE6" whatsapp-app.pro && make -j"$(nproc)")

echo "==> Installing to ~/.local..."
pkill -x whatsapp-app 2>/dev/null || true
sleep 0.5 || true

mkdir -p "$HOME/.local/bin" \
         "$HOME/.local/share/applications" \
         "$HOME/.local/share/icons/hicolor/512x512/apps" \
         "$HOME/.local/share/icons/hicolor/scalable/apps"

install -m 755 "$WORKDIR/target/release/whatsapp-rust" "$HOME/.local/bin/whatsapp-rust"
install -m 755 "$WORKDIR/app/whatsapp-app" "$HOME/.local/bin/whatsapp-app"
install -m 644 "$WORKDIR/app/whatsapp-icon.png" "$HOME/.local/share/icons/hicolor/512x512/apps/local-whatsapp.png"
install -m 644 "$WORKDIR/app/whatsapp-icon.svg" "$HOME/.local/share/icons/hicolor/scalable/apps/local-whatsapp.svg"

if command -v rsvg-convert >/dev/null 2>&1; then
  for sz in 32 48 64 128 256; do
    mkdir -p "$HOME/.local/share/icons/hicolor/${sz}x${sz}/apps"
    rsvg-convert -w "$sz" -h "$sz" "$WORKDIR/app/whatsapp-icon.svg" \
      -o "$HOME/.local/share/icons/hicolor/${sz}x${sz}/apps/local-whatsapp.png"
  done
fi

cat > "$HOME/.local/share/applications/${APP_ID}.desktop" << EOF
[Desktop Entry]
Type=Application
Name=WhatsApp
GenericName=WhatsApp Web Client
Comment=WhatsApp desktop with optional password lock
Exec=$HOME/.local/bin/whatsapp-rust
Icon=local-whatsapp
Terminal=false
Categories=Network;InstantMessaging;Chat;Qt;
StartupWMClass=${APP_ID}
StartupNotify=true
X-GNOME-UsesNotifications=true
EOF

gtk-update-icon-cache -f -t "$HOME/.local/share/icons/hicolor" 2>/dev/null || true
update-desktop-database "$HOME/.local/share/applications" 2>/dev/null || true

echo ""
echo "WhatsApp Desktop installed successfully!"
echo "Launch it from your app menu ('WhatsApp') or run: ~/.local/bin/whatsapp-rust"
exit 0
__ARCHIVE_BELOW__
INSTALLER_HEADER

base64 "$TMP_TAR" >> "$OUT"
chmod +x "$OUT"
echo "Built installer: $OUT ($(du -h "$OUT" | cut -f1))"
