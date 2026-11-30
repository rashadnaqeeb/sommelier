#!/bin/sh
# Build everything Sommelier installs into one folder, the payload: the helper (self-contained), the Windows DLLs
# and NVDA server (rebuilt with win/build.sh when mingw-w64 is there), the sommelier and sommelier-run scripts, the
# voices.txt template, the scripts that install it, and a version file. install.sh installs a payload at once; the
# Sommelier app carries one and installs it when it opens.
#   mac/build-payload.sh <empty or new folder>
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?usage: build-payload.sh <folder>}
mkdir -p "$out"
out=$(cd "$out" && pwd)
dotnet=$(command -v dotnet || echo "$HOME/.dotnet/dotnet")
"$dotnet" publish "$here/Sommelier/Sommelier.csproj" -c Release -o "$out/helper" --nologo -v quiet
win="$here/../win/out"
if command -v x86_64-w64-mingw32-gcc > /dev/null && command -v i686-w64-mingw32-gcc > /dev/null; then
  sh "$here/../win/build.sh" > /dev/null
fi
for arch in x86 x64; do
  mkdir -p "$out/win/$arch"
  for f in prism_orca_bridge.dll nvdaControllerClient.dll sommelier_sapi.dll sommelier_nvda.exe; do
    if [ ! -f "$win/$arch/$f" ]; then
      echo "build-payload.sh: win/out/$arch/$f is not built and mingw-w64 is missing (brew install mingw-w64)" >&2
      exit 1
    fi
    cp "$win/$arch/$f" "$out/win/$arch/"
  done
done
# `sommelier install` unpacks installers with innoextract and 7-Zip's 7zz, copied from Homebrew (brew install
# innoextract sevenzip) with the libraries innoextract links (Boost, liblzma) beside them in tools/lib, each pointed
# at its copy and signed again (ad hoc here; build-app.sh signs everything with the Developer ID).
mkdir -p "$out/tools/lib"
bundle_libs() { # <Mach-O file> <how it reaches tools/lib>
  otool -L "$1" | awk 'NR > 1 { print $1 }' | grep -E '^/(opt/homebrew|usr/local)/' | while IFS= read -r dep; do
    name=$(basename "$dep")
    if [ ! -f "$out/tools/lib/$name" ]; then
      cp -L "$dep" "$out/tools/lib/$name"
      chmod 644 "$out/tools/lib/$name"
      install_name_tool -id "@loader_path/$name" "$out/tools/lib/$name" 2> /dev/null
      bundle_libs "$out/tools/lib/$name" "@loader_path"
    fi
    install_name_tool -change "$dep" "$2/$name" "$1" 2> /dev/null
  done
}
for tool in innoextract 7zz; do
  src=$(command -v "$tool" || true)
  if [ -z "$src" ]; then
    echo "build-payload.sh: $tool is missing (brew install innoextract sevenzip)" >&2
    exit 1
  fi
  cp -L "$src" "$out/tools/$tool"
  chmod 755 "$out/tools/$tool"
  bundle_libs "$out/tools/$tool" "@loader_path/lib"
done
for f in "$out/tools/lib/"* "$out/tools/innoextract" "$out/tools/7zz"; do
  codesign --force --sign - "$f" 2> /dev/null
done
if otool -L "$out/tools/innoextract" "$out/tools/7zz" "$out/tools/lib/"* | grep -qE '^\s/(opt/homebrew|usr/local)/'; then
  echo "build-payload.sh: a tool still links a library outside the payload" >&2
  exit 1
fi
cp "$here/scripts/sommelier" "$here/scripts/sommelier-run" "$here/install-payload.sh" "$here/link-command.sh" \
  "$here/voices.txt" "$out/"
chmod 755 "$out/sommelier" "$out/sommelier-run" "$out/install-payload.sh" "$out/link-command.sh"
# The version and when it was built, so a rebuilt payload of the same version still installs.
echo "$(cat "$here/../VERSION") $(date -u +%Y%m%dT%H%M%SZ)" > "$out/version"
