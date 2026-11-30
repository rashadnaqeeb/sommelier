#!/bin/bash
# Build Sommelier.app, the download for players: the app (mac/App) with the payload (build-payload.sh) inside,
# signed with the Developer ID and the hardened runtime, notarized and stapled, and zipped.
#   mac/build-app.sh [--no-notarize]
# Makes dist/Sommelier.app and dist/Sommelier-<version>.zip. Needs Xcode's command line tools, the .NET SDK,
# mingw-w64 (or win/out already built), the Developer ID certificate in the keychain, and a notarytool keychain
# profile named "notary" (xcrun notarytool store-credentials notary ...). Without the certificate it signs ad hoc,
# which runs only on this Mac. --no-notarize skips the upload, for testing.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/.." && pwd)
version=$(cat "$repo/VERSION")
identity="Developer ID Application: Rashad Naqeeb (D5L87433H8)"
profile="notary"
notarize=1
[ "${1:-}" = "--no-notarize" ] && notarize=0

dist="$repo/dist"
app="$dist/Sommelier.app"
zip="$dist/Sommelier-$version.zip"
rm -rf "$app" "$zip"
mkdir -p "$dist"

echo "== Building the app"
(cd "$here/App" && swift build -c release --arch arm64 > /dev/null)
bin=$(cd "$here/App" && swift build -c release --arch arm64 --show-bin-path)
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp "$bin/Sommelier" "$app/Contents/MacOS/Sommelier"
sed "s/VERSION/$version/g" "$here/App/Resources/Info.plist" > "$app/Contents/Info.plist"
cp "$repo/LICENSE" "$repo/THIRD-PARTY-NOTICES.md" "$app/Contents/Resources/"
cp -R "$repo/licenses" "$app/Contents/Resources/licenses"

echo "== Building the payload"
sh "$here/build-payload.sh" "$app/Contents/Resources/payload"
cp -R "$here/Sommelier/native/prism/LICENSES" "$app/Contents/Resources/payload/helper/prism-LICENSES"
cp "$here/Sommelier/native/prism/NOTICE" "$app/Contents/Resources/payload/helper/prism-NOTICE"

echo "== Signing"
identities=$(security find-identity -v -p codesigning)
if grep -qF "$identity" <<<"$identities"; then
  sign=(codesign --force --options runtime --timestamp --sign "$identity")
else
  echo "warning: '$identity' is not in the keychain; signing ad hoc (runs on this Mac only)" >&2
  sign=(codesign --force --sign -)
  notarize=0
fi
# Every Mach-O file inside first (the .NET runtime's dylibs, Prism), then the helper with the entitlements .NET and
# Prism's plugins need, then the app.
sign_one() {
  local out
  out=$("${sign[@]}" "$@" 2>&1) || { echo "$out" >&2; return 1; }
}
helper="$app/Contents/Resources/payload/helper/Sommelier"
while IFS= read -r -d '' f; do
  if [ "$f" != "$helper" ] && file -b "$f" | grep -q 'Mach-O'; then
    sign_one "$f"
  fi
done < <(find "$app/Contents/Resources" -type f -print0)
sign_one --entitlements "$here/App/Resources/helper.entitlements" "$helper"
sign_one "$app"
codesign --verify --deep --strict "$app"

make_zip() {
  rm -f "$zip"
  ditto -c -k --sequesterRsrc --keepParent "$app" "$zip"
}
make_zip

if [ "$notarize" = 1 ]; then
  echo "== Notarizing (a few minutes)"
  result=$(xcrun notarytool submit "$zip" --keychain-profile "$profile" --wait 2>&1) || true
  grep -E 'status:|id:' <<<"$result" | head -3 || true
  if ! grep -q "status: Accepted" <<<"$result"; then
    echo "$result" >&2
    id=$(awk '/^  id:/ { print $2; exit }' <<<"$result")
    [ -n "$id" ] && xcrun notarytool log "$id" --keychain-profile "$profile" || true
    echo "error: notarization failed" >&2
    exit 1
  fi
  xcrun stapler staple "$app" > /dev/null
  make_zip
  spctl -a -vv "$app" 2>&1 | head -2
  echo "Built $zip (notarized)"
else
  echo "Built $zip (not notarized)"
fi
