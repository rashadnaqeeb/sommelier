#!/bin/sh
# Register the test tone voice (tone_engine.dll, built by win/build.sh) in a throwaway Wine prefix, in both
# bitnesses, and make it the default voice. Never point this at a bottle you play in.
#   WINEPREFIX=/path/to/test-prefix win/tests/sapi/register_tone.sh
# The test programs then run from that prefix, for example:
#   wineloader win/out/x64/tests/sapi_check.exe
#   wineloader cscript //nologo 'C:\spike\sapi_check.vbs'
#   wineloader 'C:\windows\Microsoft.NET\Framework\v4.0.30319\csc.exe' /r:<wine-mono System.Speech.dll> ...
# The engine logs to drive_c/sapi_spike.log.
set -eu
: "${WINEPREFIX:?set WINEPREFIX to a throwaway prefix}"
here=$(cd "$(dirname "$0")" && pwd)
out="$here/../../out"
W=/Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin/wineloader
mkdir -p "$WINEPREFIX/drive_c/spike/x86" "$WINEPREFIX/drive_c/spike/x64"
cp "$out/x86/tests/tone_engine.dll" "$WINEPREFIX/drive_c/spike/x86/"
cp "$out/x64/tests/tone_engine.dll" "$WINEPREFIX/drive_c/spike/x64/"
cp "$here/sapi_check.vbs" "$here/speech_check.cs" "$WINEPREFIX/drive_c/spike/"
clsid='{30DF3551-2AA3-40F6-91D1-8F40E567E31F}'
tok='HKLM\SOFTWARE\Microsoft\Speech\Voices\Tokens\SpikeTone'
for view in 32 64; do
  dll='C:\spike\x64\tone_engine.dll'
  [ $view = 32 ] && dll='C:\spike\x86\tone_engine.dll'
  "$W" reg add "HKLM\\SOFTWARE\\Classes\\CLSID\\$clsid\\InprocServer32" /ve /d "$dll" /f /reg:$view
  "$W" reg add "HKLM\\SOFTWARE\\Classes\\CLSID\\$clsid\\InprocServer32" /v ThreadingModel /d Both /f /reg:$view
  "$W" reg add "$tok" /ve /d "Spike Tone" /f /reg:$view
  "$W" reg add "$tok" /v 409 /d "Spike Tone" /f /reg:$view
  "$W" reg add "$tok" /v CLSID /d "$clsid" /f /reg:$view
  for kv in "Name:Spike Tone" Gender:Female Age:Adult Language:409 Vendor:Sommelier; do
    "$W" reg add "$tok\\Attributes" /v "${kv%%:*}" /d "${kv#*:}" /f /reg:$view
  done
  # Wine's SAPI reads only DefaultDefaultTokenId; System.Speech reads HKCU's DefaultTokenId.
  "$W" reg add 'HKLM\SOFTWARE\Microsoft\Speech\Voices' /v DefaultDefaultTokenId \
    /d 'HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Speech\Voices\Tokens\SpikeTone' /f /reg:$view
done
"$W" reg add 'HKCU\Software\Microsoft\Speech\Voices' /v DefaultTokenId \
  /d 'HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Speech\Voices\Tokens\SpikeTone' /f
echo registered
