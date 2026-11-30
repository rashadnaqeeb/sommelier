#!/bin/sh
# Build the Windows-side DLLs with mingw-w64 (brew install mingw-w64). Output: win/out/{x64,x86}/.
# No C runtime and no import but kernel32: a DLL must load into a game without pulling anything else in
# (see win/common/sommelier_client.h).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
common="$here/common/sommelier_client.c"

# build <arch> <output name> <source>...
build() {
  arch=$1 name=$2
  shift 2
  case $arch in
    x64) cc=x86_64-w64-mingw32-gcc; entry=DllMain ;;
    x86) cc=i686-w64-mingw32-gcc; entry=_DllMain@12 ;;
  esac
  out="$here/out/$arch"
  mkdir -p "$out"
  # --kill-at: __stdcall exports undecorated (nvdaController_speakText, not nvdaController_speakText@4), as
  # the DLLs these stand in for export them.
  "$cc" -O2 -Wall -Wextra -Werror -shared -nostdlib -fno-builtin -fno-stack-protector -mno-stack-arg-probe \
    -Wl,--entry,"$entry" -Wl,--no-insert-timestamp -Wl,--kill-at -o "$out/$name" "$@" "$common" -lkernel32
  echo "built $out/$name"
}

# sommelier_sapi.dll: a COM server, so it also imports ole32, oleaut32, advapi32 and user32, which a
# program that uses SAPI has loaded already. Still no C runtime. Its type library goes in as a resource.
build_sapi() {
  arch=$1
  case $arch in
    x64) cc=x86_64-w64-mingw32-gcc; windres=x86_64-w64-mingw32-windres; entry=DllMain ;;
    x86) cc=i686-w64-mingw32-gcc; windres=i686-w64-mingw32-windres; entry=_DllMain@12 ;;
  esac
  out="$here/out/$arch"
  mkdir -p "$out"
  res=$(mktemp -t sommelier_sapi_res).o
  (cd "$here/sapi" && "$windres" -i sommelier_sapi.rc -o "$res")
  "$cc" -O2 -Wall -Wextra -Werror -shared -nostdlib -fno-builtin -fno-stack-protector -mno-stack-arg-probe \
    -Wl,--entry,"$entry" -Wl,--no-insert-timestamp -Wl,--enable-stdcall-fixup -o "$out/sommelier_sapi.dll" \
    "$here"/sapi/*.c "$common" "$res" "$here/sapi/sommelier_sapi.def" \
    -lole32 -loleaut32 -luuid -ladvapi32 -luser32 -lkernel32 -lgcc
  rm -f "$res"
  echo "built $out/sommelier_sapi.dll"
}

# sommelier_nvda.exe: NVDA's controller server, a Windows service in the bottle. A program of its own,
# so it may use the C runtime; widl generates its RPC stubs from nvda_server/nvdaController.idl.
build_nvda_server() {
  arch=$1
  case $arch in
    x64) cc=x86_64-w64-mingw32-gcc; widl="x86_64-w64-mingw32-widl --win64" ;;
    x86) cc=i686-w64-mingw32-gcc; widl="i686-w64-mingw32-widl --win32" ;;
  esac
  out="$here/out/$arch"
  gen="$here/out/gen/$arch"
  mkdir -p "$out" "$gen"
  $widl -s -h -H "$gen/nvdaController.h" -S "$gen/nvdaController_s.c" "$here/nvda_server/nvdaController.idl"
  # widl's stubs leave a reserved field to zero initialisation.
  "$cc" -O2 -Wall -Wextra -Werror -Wno-missing-field-initializers -municode -Wl,--no-insert-timestamp -I"$gen" \
    -o "$out/sommelier_nvda.exe" "$here/nvda_server/nvda_server.c" "$gen/nvdaController_s.c" "$common" \
    -lrpcrt4 -ladvapi32
  echo "built $out/sommelier_nvda.exe"
}

for arch in x64 x86; do
  build $arch prism_orca_bridge.dll "$here/prism_orca_bridge/prism_orca_bridge.c"
  build $arch nvdaControllerClient.dll "$here/nvda_controller/nvda_controller.c"
  build_sapi $arch
  build_nvda_server $arch
done
# The suffixed names older clients use: one DLL, copied under the name each architecture expects.
cp "$here/out/x86/nvdaControllerClient.dll" "$here/out/x86/nvdaControllerClient32.dll"
cp "$here/out/x64/nvdaControllerClient.dll" "$here/out/x64/nvdaControllerClient64.dll"

# Test programs, with the C runtime: win/out/{x64,x86}/tests/.
for arch in x64 x86; do
  case $arch in
    x64) cc=x86_64-w64-mingw32-gcc ;;
    x86) cc=i686-w64-mingw32-gcc ;;
  esac
  mkdir -p "$here/out/$arch/tests"
  "$cc" -O2 -Wall -Wextra -Werror -o "$here/out/$arch/tests/prism_check.exe" "$here/tests/prism_check.c"
  "$cc" -O2 -Wall -Wextra -Werror -o "$here/out/$arch/tests/nvda_check.exe" "$here/tests/nvda_check.c"
  "$cc" -O2 -Wall -Wextra -Werror -o "$here/out/$arch/tests/tolk_check.exe" "$here/tests/tolk_check.c"
  "$cc" -O2 -Wall -Wextra -Werror -o "$here/out/$arch/tests/nvda_thread_check.exe" "$here/tests/nvda_thread_check.c"
  "$cc" -O2 -Wall -Wextra -Werror -o "$here/out/$arch/tests/override_check.exe" "$here/tests/override_check.c"
  "$cc" -O2 -Wall -Wextra -Werror -shared -o "$here/out/$arch/tests/test_proxy.dll" "$here/tests/test_proxy.c"
  "$cc" -O2 -Wall -Wextra -Werror -o "$here/out/$arch/tests/render_check.exe" "$here/tests/render_check.c" "$common"
  "$cc" -O2 -Wall -Wextra -Werror -o "$here/out/$arch/tests/say_check.exe" "$here/tests/say_check.c" "$common"
  "$cc" -O2 -Wall -Wextra -Werror -municode -o "$here/out/$arch/tests/onecore_check.exe" "$here/tests/onecore_check.c" \
    -lruntimeobject -lole32 -luuid
  # SAPI tests: a tone voice and programs that drive SAPI. See tests/sapi/register_tone.sh.
  t="$here/tests/sapi"
  "$cc" -O2 -Wall -Wextra -Werror -shared -static-libgcc -Wl,--kill-at -o "$here/out/$arch/tests/tone_engine.dll" \
    "$t/tone_engine.c" -lole32 -luuid
  "$cc" -O2 -Wall -Wextra -Werror -municode -o "$here/out/$arch/tests/sapi_check.exe" "$t/sapi_check.c" \
    -lole32 -loleaut32 -luuid
  "$cc" -O2 -Wall -Wextra -Werror -municode -o "$here/out/$arch/tests/typelib_check.exe" "$t/typelib_check.c" \
    -lole32 -loleaut32
  "$cc" -O2 -Wall -Wextra -Werror -o "$here/out/$arch/tests/treatas_check.exe" "$t/treatas_check.c" -lole32
done
echo "built tests"
