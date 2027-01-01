#!/usr/bin/env bash
# Packages a built app for this system into dist/. Usage: scripts/package.sh APP
#   macOS: dist/<Name>.app, signed ad hoc for this Mac; scripts/sign-mac.sh signs it for others
#   Linux: dist/<app>-<version>-linux-<arch>.tar.gz
#   Windows: dist/<app>-<version>-windows-x64.zip
# shellcheck source=scripts/lib.sh
source "$(dirname "$0")/lib.sh"
# shellcheck source=scripts/toolchain.env
source "$ROOT/scripts/toolchain.env"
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
  if [[ "$APP" == "app-store" || "$APP" == "tight" ]]; then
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
  elif [[ "$APP" == "tight" ]]; then
    extra_plist='
  <key>NSCameraUsageDescription</key><string>Tight uses the camera only when you click Camera during a call.</string>
  <key>NSMicrophoneUsageDescription</key><string>Tight uses the microphone only when you start or answer a call.</string>'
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
  if [[ "$APP" == "app-store" || "$APP" == "tight" ]]; then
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
  sed "s/@APP_BIN@/$APP_BIN/g" "$ROOT/scripts/linux-launch.sh.in" > "$dir/$APP_BIN-launch"
  chmod 755 "$dir/$APP_BIN-launch"
  cp "${WGPU_PREFIX:-/usr/local}/lib/libwgpu_native.so" "$dir/lib/"
  cp "${WGPU_PREFIX:-/usr/local}"/share/wgpu-native/LICENSE* "$dir/lib/" 2>/dev/null || true
  cp "$ICON" "$dir/$APP.png"
  cat > "$dir/$APP.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=$APP_NAME
Comment=$APP_COMMENT
Exec=$APP_BIN-launch
Icon=$APP
Categories=Network;Monitor;
DESKTOP
  docs "$dir"
  # Plain ustar matches packages/x0x_base/archive.blood (rejects PAX/GNU-long/AppleDouble).
  # Note: ustar limits UIDs to <= 2097151 and path lengths to 100+155 chars (fine on CI/packaged trees).
  COPYFILE_DISABLE=1 tar --format=ustar -C "$DIST" -czf "$DIST/$NAME.tar.gz" "$NAME"
  echo "packaged dist/$NAME.tar.gz"
}

sha256_file() {
  local file="$1" win_file
  if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$file" | awk '{print $1}' | tr -d '\134\r' | tr '[:upper:]' '[:lower:]'
  elif command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "$file" | awk '{print $1}' | tr -d '\134\r' | tr '[:upper:]' '[:lower:]'
  elif command -v certutil >/dev/null 2>&1; then
    win_file="$file"
    if command -v cygpath >/dev/null 2>&1; then
      win_file="$(cygpath -w "$file")"
    fi
    certutil -hashfile "$win_file" SHA256 | sed -n '2p' | tr -d '[:space:]\r' | tr '[:upper:]' '[:lower:]'
  else
    echo "no SHA-256 tool available (tried sha256sum, shasum, certutil)" >&2
    exit 1
  fi
}

windows() {
  local dir="$DIST/$NAME" got
  rm -rf "$dir"
  mkdir -p "$dir"
  cp "$DIST/$APP_BIN.exe" "$dir/"
  if [[ "$APP" == "app-store" || "$APP" == "tight" ]]; then
    if [[ "$ARCH" != "x64" ]]; then
      echo "app-store Windows packaging only supports x64 (pinned WEBVIEW2_LOADER_X64_SHA256); got ARCH=$ARCH" >&2
      exit 1
    fi
    if [[ -z "${X0X_WEBVIEW2_LOADER_DLL:-}" || ! -f "$X0X_WEBVIEW2_LOADER_DLL" ]]; then
      echo "X0X_WEBVIEW2_LOADER_DLL must be set to an existing WebView2Loader.dll file for app-store Windows packaging" >&2
      exit 1
    fi
    if [[ -z "${WEBVIEW2_LOADER_X64_SHA256:-}" ]]; then
      echo "WEBVIEW2_LOADER_X64_SHA256 is unset or empty in scripts/toolchain.env" >&2
      exit 1
    fi
    got="$(sha256_file "$X0X_WEBVIEW2_LOADER_DLL")"
    if [[ "$got" != "$WEBVIEW2_LOADER_X64_SHA256" ]]; then
      echo "WebView2Loader.dll SHA-256 mismatch for $X0X_WEBVIEW2_LOADER_DLL: expected $WEBVIEW2_LOADER_X64_SHA256, got $got" >&2
      exit 1
    fi
    cp "$X0X_WEBVIEW2_LOADER_DLL" "$dir/WebView2Loader.dll"
    cp "$ROOT/packages/x0x_wasm_host/c/vendor/LICENSE-WebView2.txt" "$dir/LICENSE-WebView2.txt"
  fi
  docs "$dir"
  (cd "$DIST" && rm -f "$NAME.zip" && 7z a -bso0 "$NAME.zip" "$NAME")
  echo "packaged dist/$NAME.zip"
}

if [[ "$OS" == macos ]]; then mac; else "$OS"; fi
