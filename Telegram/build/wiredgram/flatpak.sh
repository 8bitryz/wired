#!/bin/bash
set -euo pipefail

binary=$1
bundle=$2
id=io.github.batyka2001.wiredgram
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
app=$work/app
install -Dm755 "$binary" "$app/files/libexec/WiredGram"
install -Dm755 Telegram/build/wiredgram/flatpak-launch.sh "$app/files/bin/WiredGram"
install -Dm644 "lib/xdg/$id.desktop" "$app/files/share/applications/$id.desktop"
install -Dm644 "lib/xdg/$id.metainfo.xml" "$app/files/share/metainfo/$id.metainfo.xml"
install -Dm644 Telegram/Resources/art/logo_256.png "$app/files/share/icons/hicolor/256x256/apps/$id.png"
mkdir -p "$app/files/share/dbus-1/services"
sed 's|@CMAKE_INSTALL_FULL_BINDIR@|/app/bin|' "lib/xdg/$id.service" > "$app/files/share/dbus-1/services/$id.service"
cat > "$app/metadata" <<META
[Application]
name=$id
runtime=org.freedesktop.Platform/x86_64/25.08
sdk=org.freedesktop.Sdk/x86_64/25.08
META
flatpak build-finish --command=WiredGram --share=network --share=ipc \
  --socket=wayland --socket=fallback-x11 --socket=pulseaudio --device=dri \
  --filesystem=~/.icons:ro \
  --env=XCURSOR_PATH=~/.icons:/run/host/user-share/icons:/run/host/share/icons:/usr/share/icons:/usr/share/pixmaps \
  --filesystem=xdg-download --talk-name=org.kde.StatusNotifierWatcher "$app"
flatpak build-export --disable-sandbox "$work/repo" "$app" stable
flatpak build-bundle --runtime-repo=https://flathub.org/repo/flathub.flatpakrepo \
  "$work/repo" "$bundle" "$id" stable
test -s "$bundle"
