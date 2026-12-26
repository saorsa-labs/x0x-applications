#!/usr/bin/env bash
# Packages a built app for this system into dist/. Usage: scripts/package.sh APP
#   macOS: dist/<Name>.app, signed ad hoc for this Mac; scripts/sign-mac.sh signs it for others
#   Linux: dist/<app>-<version>-linux-<arch>.tar.gz
#   Windows: dist/<app>-<version>-windows-x64.zip
# shellcheck source=scripts/lib.sh
source "$(dirname "$0")/lib.sh"
ICON="$ROOT/apps/$APP/bundle/icon.png"
[[ -f "$DIST/$APP_BIN$EXE" ]] || { echo "run scripts/build.sh $APP first" >&2; exit 1; }

ENTITLEMENTS_DIR=""
cleanup_entitlements() {
  if [[ -n "$ENTITLEMENTS_DIR" ]]; then
    rm -rf "$ENTITLEMENTS_DIR"
  fi
}
trap cleanup_entitlements EXIT

mac() {
  local app="$DIST/$APP_NAME.app" set extra_plist=""
  rm -rf "$app"
  mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
  cp "$DIST/$APP_BIN" "$app/Contents/MacOS/$APP_BIN"
  set="$(mktemp -d)/icon.iconset"
  mkdir "$set"
  for size in 16 32 128 256 512; do
    sips -z $size $size "$ICON" --out "$set/icon_${size}x${size}.png" >/dev/null
    sips -z $((size * 2)) $((size * 2)) "$ICON" --out "$set/icon_${size}x${size}@2x.png" >/dev/null
  done
  iconutil -c icns "$set" -o "$app/Contents/Resources/icon.icns"
  if [[ "$APP" == "app-store" ]]; then
    extra_plist='
  <key>NSAppTransportSecurity</key>
  <dict>
    <key>NSExceptionDomains</key>
    <dict>
      <key>localhost</key>
      <dict>
        <key>NSIncludesSubdomains</key><true/>
        <key>NSExceptionAllowsInsecureHTTPLoads</key><true/>
      </dict>
    </dict>
  </dict>
  <key>NSCameraUsageDescription</key><string>Pre-alpha: a pinned web app you open may ask to use the camera.</string>
  <key>NSMicrophoneUsageDescription</key><string>Pre-alpha: a pinned web app you open may ask to use the microphone.</string>'
  fi
  cat > "$app/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleExecutable</key><string>$APP_BIN</string>
  <key>CFBundleIconFile</key><string>icon</string>
  <key>CFBundleIdentifier</key><string>$APP_ID</string>
  <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
  <key>CFBundleName</key><string>$APP_NAME</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$VERSION</string>
  <key>CFBundleVersion</key><string>$VERSION</string>
  <key>LSMinimumSystemVersion</key><string>15.0</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSHumanReadableCopyright</key><string>Copyright Saorsa Labs</string>${extra_plist}
</dict>
</plist>
PLIST
  plutil -lint "$app/Contents/Info.plist"
  if [[ "$APP" == "app-store" ]]; then
    ENTITLEMENTS_DIR="$(mktemp -d)"
    local entitlements_plist="$ENTITLEMENTS_DIR/entitlements.plist"
    cat > "$entitlements_plist" <<'ENTITLEMENTS'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>com.apple.security.device.camera</key>
  <true/>
  <key>com.apple.security.device.audio-input</key>
  <true/>
</dict>
</plist>
ENTITLEMENTS
    plutil -lint "$entitlements_plist"
    codesign --force --options runtime --entitlements "$entitlements_plist" --sign - "$app"
  else
    codesign --force --options runtime --sign - "$app"
  fi
  codesign --verify --strict "$app"
  echo "packaged dist/$APP_NAME.app"
}

docs() { cp "$ROOT/LICENSE-MIT" "$ROOT/LICENSE-APACHE" "$1/"; cp "$ROOT/apps/$APP/README.md" "$1/README.md"; }

linux() {
  local dir="$DIST/$NAME"
  rm -rf "$dir"
  mkdir -p "$dir/lib"
  cp "$DIST/$APP_BIN" "$dir/"
  cp "${WGPU_PREFIX:-/usr/local}/lib/libwgpu_native.so" "$dir/lib/"
  cp "${WGPU_PREFIX:-/usr/local}"/share/wgpu-native/LICENSE* "$dir/lib/" 2>/dev/null || true
  cp "$ICON" "$dir/$APP.png"
  cat > "$dir/$APP.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=$APP_NAME
Comment=$APP_COMMENT
Exec=$APP_BIN
Icon=$APP
Categories=Network;Monitor;
DESKTOP
  docs "$dir"
  # Plain ustar matches packages/x0x_base/archive.blood (rejects PAX/GNU-long/AppleDouble).
  # Note: ustar limits UIDs to <= 2097151 and path lengths to 100+155 chars (fine on CI/packaged trees).
  COPYFILE_DISABLE=1 tar --format=ustar -C "$DIST" -czf "$DIST/$NAME.tar.gz" "$NAME"
  echo "packaged dist/$NAME.tar.gz"
}

windows() {
  local dir="$DIST/$NAME"
  rm -rf "$dir"
  mkdir -p "$dir"
  cp "$DIST/$APP_BIN.exe" "$dir/"
  if [[ "$APP" == "app-store" && -n "${X0X_WEBVIEW2_LOADER_DLL:-}" && -f "$X0X_WEBVIEW2_LOADER_DLL" ]]; then
    cp "$X0X_WEBVIEW2_LOADER_DLL" "$dir/WebView2Loader.dll"
    cp "$ROOT/packages/x0x_wasm_host/c/vendor/LICENSE-WebView2.txt" "$dir/LICENSE-WebView2.txt"
  fi
  docs "$dir"
  (cd "$DIST" && rm -f "$NAME.zip" && 7z a -bso0 "$NAME.zip" "$NAME")
  echo "packaged dist/$NAME.zip"
}

if [[ "$OS" == macos ]]; then mac; else "$OS"; fi
