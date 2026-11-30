#!/bin/sh
# Regenerate speechlib32.tlb and speechlib64.tlb, the corrected SpeechLib type library that sommelier_sapi.dll
# carries (CLAUDE.md, SAPI), one for each bitness, from Wine 11.0's SAPI IDL. Needs curl, mingw-w64's widl
# and CrossOver (for stdole2.tlb). The results are checked in, so building the DLL needs none of this.
#
# Two changes to Wine's IDL:
# - Every VARIANT * parameter declared defaultvalue(NULL) or defaultvalue(0) becomes optional. widl stores those
#   defaults as a VT_VARIANT, which pywin32's makepy cannot convert, and accessible_output2 games crash at startup
#   (CLAUDE.md, SAPI).
# - The library block at the end of sapi.idl is replaced by library.idl (its own library ID, SpVoice's events,
#   SpMemoryStream).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
widl=$(command -v x86_64-w64-mingw32-widl || true)
[ -n "$widl" ] || { echo "make_typelib.sh: x86_64-w64-mingw32-widl not found (brew install mingw-w64)" >&2; exit 1; }
stdole=/Applications/CrossOver.app/Contents/SharedSupport/CrossOver/lib/wine/x86_64-windows/stdole2.tlb
[ -f "$stdole" ] || { echo "make_typelib.sh: $stdole not found" >&2; exit 1; }

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
base=https://gitlab.winehq.org/wine/wine/-/raw/wine-11.0/include
for f in sapi.idl sapiaut.idl oaidl.idl objidl.idl objidlbase.idl unknwn.idl wtypes.idl ocidl.idl oleidl.idl \
         servprov.idl urlmon.idl msxml.idl xmldom.idl xmldso.idl; do
  curl -sfL -o "$work/$f" "$base/$f" || { echo "make_typelib.sh: could not fetch $base/$f" >&2; exit 1; }
done
cp "$stdole" "$work/"

sed -E 's/defaultvalue\((NULL|0)\)\]( *)(const )?VARIANT *\*/optional]\2\3VARIANT */' "$work/sapiaut.idl" > "$work/fixed.idl"
mv "$work/fixed.idl" "$work/sapiaut.idl"
if grep -E 'defaultvalue\((NULL|0)\)\] *(const )?VARIANT *\*' "$work/sapiaut.idl"; then
  echo "make_typelib.sh: a VARIANT * default is left" >&2
  exit 1
fi

line=$(grep -n 'helpstring("Speech Object Library")' "$work/sapi.idl" | cut -d: -f1)
[ -n "$line" ] || { echo "make_typelib.sh: sapi.idl has no library block where expected" >&2; exit 1; }
head -n $((line - 2)) "$work/sapi.idl" > "$work/speechlib.idl"   # up to the "[" that opens the library's attributes
cat "$here/library.idl" >> "$work/speechlib.idl"

for bits in 32 64; do
  (cd "$work" && "$widl" --win$bits -t -I . -L . -o speechlib$bits.tlb speechlib.idl)
  cp "$work/speechlib$bits.tlb" "$here/speechlib$bits.tlb"
  echo "wrote $here/speechlib$bits.tlb"
done
