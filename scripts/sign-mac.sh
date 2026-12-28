#!/usr/bin/env bash
# Signs, notarizes and staples dist/<Name>.app, then makes a signed disk image.
# Usage: scripts/sign-mac.sh APP
# Needs MACOS_SIGNING_IDENTITY and the MACOS_NOTARIZATION_* values in the environment.
# shellcheck source=scripts/lib.sh
source "$(dirname "$0")/lib.sh"
: "${MACOS_SIGNING_IDENTITY:?}" "${MACOS_NOTARIZATION_APPLE_ID:?}" "${MACOS_NOTARIZATION_PASSWORD:?}" "${MACOS_NOTARIZATION_TEAM_ID:?}"
BUNDLE="$DIST/$APP_NAME.app"
DMG="$DIST/$NAME.dmg"

ENTITLEMENTS_DIR=""
cleanup_entitlements() {
  if [[ -n "$ENTITLEMENTS_DIR" ]]; then
    rm -rf "$ENTITLEMENTS_DIR"
  fi
}
trap cleanup_entitlements EXIT

# An "Invalid" result can still exit 0, so check the status itself.
notarize() {
  local out id
  out="$(xcrun notarytool submit "$1" --apple-id "$MACOS_NOTARIZATION_APPLE_ID" --password "$MACOS_NOTARIZATION_PASSWORD" \
    --team-id "$MACOS_NOTARIZATION_TEAM_ID" --wait --timeout 30m --output-format json)" || { echo "$out"; return 1; }
  echo "$out"
  [[ "$(plutil -extract status raw -o - - <<<"$out")" == Accepted ]] && return 0
  id="$(plutil -extract id raw -o - - <<<"$out")"
  xcrun notarytool log "$id" --apple-id "$MACOS_NOTARIZATION_APPLE_ID" --password "$MACOS_NOTARIZATION_PASSWORD" --team-id "$MACOS_NOTARIZATION_TEAM_ID"
  return 1
}

if [[ "$APP" == "app-store" || "$APP" == "tight" ]]; then
  ENTITLEMENTS_DIR="$(mktemp -d)"
  ENTITLEMENTS_PLIST="$ENTITLEMENTS_DIR/entitlements.plist"
  cat > "$ENTITLEMENTS_PLIST" <<'ENTITLEMENTS'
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
  plutil -lint "$ENTITLEMENTS_PLIST"
  codesign --force --options runtime --timestamp --entitlements "$ENTITLEMENTS_PLIST" --sign "$MACOS_SIGNING_IDENTITY" "$BUNDLE"
else
  codesign --force --options runtime --timestamp --sign "$MACOS_SIGNING_IDENTITY" "$BUNDLE"
fi
codesign --verify --deep --strict --verbose=2 "$BUNDLE"
ZIP="$(mktemp -d)/app.zip"
ditto -c -k --keepParent "$BUNDLE" "$ZIP"
notarize "$ZIP"
xcrun stapler staple "$BUNDLE"

STAGE="$(mktemp -d)"
ditto "$BUNDLE" "$STAGE/$APP_NAME.app"
ln -s /Applications "$STAGE/Applications"
rm -f "$DMG"
hdiutil create -volname "$APP_NAME" -srcfolder "$STAGE" -format UDZO -ov "$DMG"
codesign --force --timestamp --sign "$MACOS_SIGNING_IDENTITY" "$DMG"
notarize "$DMG"
xcrun stapler staple "$DMG"
spctl --assess --type execute --verbose=2 "$BUNDLE"
spctl --assess --type open --context context:primary-signature --verbose=2 "$DMG"
echo "signed $DMG"
