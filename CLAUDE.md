# Sommelier - Claude Code instructions

Sommelier lets a Windows game, or a Windows game mod, running under CrossOver (directly, or through Steam with
NotProton) speak on the Mac, through the screen reader when one is running and the system voice otherwise,
without changing the game or the mod.

It stands in for the speech interfaces those programs already call. Inside the bottle there is no screen reader
and no usable voice, so each of those interfaces is silent; Sommelier makes each one hand its text, or a request
for audio, to one helper on the Mac. It aims at common interfaces, not individual games: a game whose speech goes
through a covered interface should work with at most a file copy and a launch option. Anything more is out of
scope unless the fix is small and general.

README.md is for players and stays as short as possible. Every technical fact goes here.

## Layout

- `mac/Sommelier`: the helper, a self-contained .NET program (C#), and the `sommelier` command's verbs.
  - `Program.cs` (the listener, frames, verbs), `Renderer.cs` (`R`), `Voices.cs` (voices.txt, `sommelier
    voices`), `ReaderProbe.cs`, `Lifetime.cs`, `Pcm.cs`.
  - `Patcher.cs` (`patch`, `unpatch`), `Bottle.cs` (`bottle`), `Setup.cs` and `LaunchOptions.cs` (`setup`),
    `Games.cs` (`games`, the app's list), `Install.cs` (`install`), `Uninstall.cs` (`uninstall`), `Vdf.cs`
    (Steam's config files).
  - `Speech/`: MacSpeechBackend, copied from Non-Visual Calculus with additions; `native/prism/`: Prism 0.18.2's
    macOS library with its NOTICE and licences.
- `mac/scripts/sommelier-run`, `mac/scripts/sommelier`: the launch wrapper and the command.
- `mac/App`: the Sommelier app (Swift, AppKit), a window over the helper. `mac/App/Resources`: its Info.plist
  and the helper's entitlements.
- `mac/build-payload.sh`, `mac/install-payload.sh`, `mac/link-command.sh`, `mac/voices.txt`: the payload (below).
- `mac/install.sh`: builds a payload from source and installs it. `mac/build-app.sh`: builds the app for release.
- `VERSION`: the version, used by the app and the payload.
- `win/common`: the client core every Windows piece shares (`sommelier_client.c`, `.h`).
- `win/prism_orca_bridge`, `win/nvda_controller`, `win/sapi`, `win/nvda_server`: the stand-ins.
- `win/tests`: console test programs; `win/tests/sapi`: a tone voice and SAPI tests.
- `win/build.sh`: builds every Windows piece with mingw-w64 into `win/out` (gitignored).
- `docs/wine-keys.md`: a guide for agents on getting Control + arrows and fn + Control + arrows to Wine games
  (see Control and fn keys in games).
- `LICENSE` (MIT), `THIRD-PARTY-NOTICES.md` (Prism, NVDA's IDL, Wine's SAPI IDL, innoextract and its libraries,
  7-Zip), `licenses/` (their licence texts).
  Anything vendored or generated from someone else's source gets an entry there.

## Build and install

- `win/build.sh` (needs mingw-w64, and widl for the NVDA server).
- The payload is everything installed into `~/Library/Application Support/Sommelier`. `build-payload.sh <folder>`
  makes one: the helper (`dotnet publish`, self-contained), the Windows DLLs and NVDA server under `win/x86` and
  `win/x64` (rebuilt with `win/build.sh` when mingw-w64 is there, else taken from `win/out`), `sommelier`,
  `sommelier-run`, `install-payload.sh`, `link-command.sh`, the `voices.txt` template, `tools/` (innoextract and
  7-Zip's `7zz` from Homebrew, with innoextract's Boost, liblzma and zstd dylibs in `tools/lib`, each repointed with
  `install_name_tool` to `@loader_path` and signed again), and `version` (the version and the build time, so every
  build differs).
- `install-payload.sh`, run from a payload, copies each part beside the installed one and swaps it in, writes
  `voices.txt` only when there is none, and copies `version` last.
- `link-command.sh` links the `sommelier` command into `~/.local/bin` (the script follows the link with
  `readlink -f` to find the helper beside it) and, when that folder is not on the PATH and `~/.zprofile` does not
  mention it, adds it there.
- `mac/install.sh` builds a payload in a temporary folder, installs it and runs `link-command.sh`.
- Requirements: an Apple Silicon Mac, macOS 14 or later, CrossOver in `/Applications` (the paid version:
  NotProton needs an activated copy, and the free trial is not enough), and NotProton
  (https://github.com/NotProtonNot/NotProton) for Steam games. Building also needs the .NET SDK 10 or later,
  mingw-w64, innoextract and 7-Zip (`brew install dotnet mingw-w64 innoextract sevenzip`) and Xcode's command line
  tools.
- The built helper is `mac/Sommelier/bin/Release/net10.0/osx-arm64/Sommelier`.
- Log: `~/Library/Logs/Sommelier.log`. `SOMMELIER_ARGS=--verbose` in a game's launch options logs every line.
  `SOMMELIER_DEBUG=1` makes the Windows pieces log through OutputDebugString (`WINEDEBUG=+debugstr` shows it).
- Nothing runs at login.

## Rules

- Never change an access mod's vendored Prism: Sommelier works with mods as they ship. Don't change other repos
  from here.
- Defaults come from the system's Spoken Content settings (System Settings, Accessibility, Spoken Content).
- Never quit or restart the running screen reader to test. To test the system voice path, run the helper with
  `HOME` set to a scratch folder: it finds no Prism plugins there and uses the system voice, and Wine clients
  find its marker through the same `HOME`. Use a test port through `SOMMELIER_PORT`.
- Leave no junk. Test programs and audio games run in a throwaway Wine prefix (a temporary folder, deleted when
  the tests are done), from copies of games, never from the originals, never in a real game's prefix or a
  CrossOver bottle used for playing. A test that must use a real game's prefix removes what it added (saves,
  caches, registry keys) unless its owner wants it kept. Run `wineserver -k` on a test prefix before deleting
  it, and delete test CrossOver bottles with `cxbottle --bottle <name> --delete`.
- Each piece of work ends with a test in a real game, not only the test programs.

## What it covers

From a survey of Windows access mods and audio games (November 2026). Counts are approximate.

- Prism through its Orca backend: most access mods (about 20). Prism 0.16.x and 0.18.3 and later load the
  forwarder (tested: 0.16.6, 0.16.7, 0.18.3 in 32 and 64-bit, 0.18.4).
  - 0.18.0 to 0.18.2 leave the Orca backend out of their Windows builds, so they never look for it. They reach
    Sommelier through Prism's SAPI backend in a bottle with Sommelier's SAPI (confirmed with 0.18.2). The NVDA
    server does not change that: they check NVDA in a way Wine cannot answer. The fix for those mods is Prism
    0.18.3 or later; `sommelier patch` warns and says so. Sommelier never replaces a mod's `prism.dll`.
  - SpeechChem's own 32-bit build of 0.16.6 crashes under Wine while probing for ZDSR, Sommelier or not.
- Prism builds that pick NVDA under Wine: the Prismatoid package's build (Eliza Access, Blindfold), whose strings
  name the Orca forwarder but which tries NVDA first, and the one Bits and Chips ships, which has no Orca backend.
  They call NVDA's controller interface over RPC at `ncalrpc:[NvdaCtlr.<session>.<desktop>]` and keep NVDA
  whether anyone answers or not, so without the NVDA server every line is lost and they never fall back to SAPI.
- NVDA's controller client (`nvdaControllerClient32.dll`, `nvdaControllerClient64.dll`, the newer unsuffixed
  `nvdaControllerClient.dll`): about 20 programs. Tolk-based mods (Citizen Speaker, Civ V Access, Hand of Fate
  Access, Hearthstone Access) and games built on Tolk, BGT, NVGT, accessible_output2 and similar. All check NVDA
  before falling back to SAPI.
- SAPI 5 as the main or only voice: about 40 older games (Jim Kitchen's, the Kaldobsky/Aprone games, Tactical
  Battle). Elsewhere SAPI is only a fallback, which the NVDA and Prism pieces make unnecessary.
- Speech rendered to audio and played by the game, usually for positional voices: gdaccess (OneCore, voices
  "Mark" and "Zira"), voiceunder's damage numbers, Wrath Access, Hand of Fate's card outcomes, A Hero's Call,
  Sketchbook. All but gdaccess ask SAPI for the audio.
- DLL loaders that need a Wine override: `winhttp` (BepInEx/Doorstop), `version` (Lovely, Sorcery,
  FactorioAccess), `winmm` (Hades II Access, CK3 Access), `xinput9_1_0` (voiceunder).

Out of scope:

- Programs relying on a real screen reader reading their windows (Aurora, Les Contes de Vilgorm, the Kaldobsky
  games' NVDA and Window-Eyes modes, Tactical Battle's screen reader mode). Reading Win32 windows from the Mac is
  a different project.
- Electron and HTML games (TiTS, Corruption of Champions II, Empire of Corruption): run them in a Mac browser.
- MUD clients (MUSHclient, VIP Mud).
- JAWS, Window-Eyes, System Access, Dolphin, ZDSR and other screen reader APIs: every program found that uses
  them also tries NVDA or SAPI.
- Per-game quirks that are not cheap and general (Sanctuary in Time unpacking its speech DLLs to a temporary
  folder on every launch).
- Bottle setup that is not speech: the Windows Steam client, D3DMetal, codecs. The exceptions are what games in
  the shared bottle need to start at all: Visual Basic 6's runtime and controls, and Microsoft's .NET Framework 4.8
  (see `sommelier setup`). Those two are the only downloads, from Microsoft's own installers when first needed.

## The helper

- Started by `sommelier-run` with the game, exits with it. Two games at once share one helper. If it dies while
  a game runs, `sommelier-run` starts it again and the clients reconnect.
- Speaks through MacSpeechBackend: a screen reader's Prism plugin when one answers, VoiceOver when asked for, and
  otherwise the system voice streamed through an audio engine. On the system voice it checks every 5 seconds,
  whenever silent, for a screen reader started since (`ReaderProbe.cs`, a throwaway Prism context on the speech
  thread). If switching fails and leaves it on the system voice, it waits 2 minutes before checking again.
- Changes from Non-Visual Calculus's copy: `IsBusy` (whether the system voice still has anything to say or
  play), a render-only mode for `R`, and one fix. AVSpeech renders a text longer than about 200 characters in
  pieces split at sentence ends, with a zero-frame buffer after each; the original MacSpeechStream ended a line
  at the first one, so everything after it was dropped (44 sentences came back as 2.4 s instead of 27). A line
  now ends when the synthesizer's delegate reports it finished. The same bug is in Non-Visual Calculus and the
  other mods it was copied to.
- Listens on 127.0.0.1, port 47800 by default (`SOMMELIER_PORT`), and writes
  `~/Library/Application Support/Sommelier/listening-<port>` holding its pid and a random token. Every client
  must send the token first.
- Standalone tests cover two games, crash and restart, bad tokens and oversized frames.

## Wire protocol

Frames are one type byte, a four-byte little-endian length, then the payload; numbers in payloads are
little-endian. The helper sends nothing unasked: speaking clients never read, and treat a readable socket as one
the helper closed.

- `A`: the token. Must be first, within 2 seconds.
- `S`: speak UTF-8 text, queued behind anything already speaking.
- `X`: stop, which also clears the queue.
- `W`: watch this pid (between helpers during a handoff), answered `K` with the same pid. The second helper
  counts the handoff done only once every pid is acknowledged. It skips a marker whose pid is not running, and
  retries for up to 10 seconds when a token is refused (a stale marker from a crashed helper).
- `V`: the client's protocol version (u32), answered with `V`: the helper's version (u32) and capabilities (u32;
  bit 0 rendering, bit 1 `Q`). An older helper drops the connection at the unknown frame, which tells the client
  it cannot render. Protocol version 2 added `Q`.
- `R`: render. Request id (u32), samples per second (u32, 4000 to 192000), bits per sample (u16, 8 unsigned or
  16 signed), channels (u16, 1 or 2), rate (i32, SAPI's -10 to 10), voice name length (u16) and the UTF-8 name
  (a Windows voice name for voices.txt, or an AVSpeech name or identifier; empty for the Sommelier voice), then
  the UTF-8 text.
- `P`: request id and a piece of PCM (at most 32 KiB, whole sample frames); a `P` with the id alone ends the
  answer. `E`: request id and the UTF-8 reason it failed (a format it cannot produce, a render that stalled).
- `S` and `X` are accepted on the render connection too. SAPI sends its speech and stops there, so a stop always
  arrives before the line after it.
- `Q` (no payload): whether the `S` and `X` frames sent earlier on this connection are done. Answered `Q` and a
  u32, 0 when done, 1 while any is queued or being said. Every command is numbered when queued, and the speech
  thread publishes the number of the last one whose speech is over.
  - The system voice knows when it is done. So does a screen reader whose Prism plugin reports speaking, after
    0.3 s of grace for it to start. For any other reader each line is estimated at a quarter second plus a second
    per 17 characters, queued one after another. The client core uses the same estimate with an older helper.

## Rendering

- Render requests are answered in order on the connection that asked and never touch the speaking queue, so a
  game can render positional lines while the screen reader keeps talking. All connections share one render queue
  on the helper's speech thread; each connection's answers are converted and sent by a thread of its own, so a
  client that stops reading holds up only itself (its sends time out after 10 seconds).
- Leading and trailing silence is trimmed, as for the system voice.
- Rate 0 is the voice's own rate (see Voices). Other rates keep SAPI's meaning, 3 times faster at 10 and 3 times
  slower at -10, measured per Mac voice around that base rate. AVSpeech's rate is not a speed and its curve
  differs by voice: Eloquence's speed grows by a constant factor per step above 0.5, Samantha's by a roughly
  constant amount. So the first request at a rate other than 0 renders one sentence at 11 rates (about 0.7 s for
  Eloquence), and later requests interpolate. A rate past what the voice can do is held to its fastest or
  slowest.
- Verified with `win/tests/render_check.c` in both bitnesses: formats from 8 kHz 8-bit stereo to 48 kHz 16-bit
  stereo all the same length; -10 gives 3.01 times the length, -5 1.70, 10 is held to Eloquence's fastest (2.06
  times as fast); refused formats, blank text, voices by name and unknown ones; a render abandoned partway;
  rendering while the helper speaks (about 20 ms per line either way); two threads at once; 44 sentences in one
  request; an older helper and no helper.

## Windows client core

- `win/common/sommelier_client.c`: finds the marker through `WINEHOMEDIR`, checks it is fresh, reads the token,
  connects with a short timeout, sends frames, notices a closed socket and reconnects once. Kernel32 only; loads
  Winsock on first use, so a DLL never called costs nothing. Every DLL is built for x86 and x64.
- `sml_render_utf8`/`utf16` render; `sml_say_utf16`, `sml_say_stop` and `sml_said` speak, stop and ask whether
  everything said is over, on the render connection.
- A program must call `sml_attach()` before anything else; test programs that skip it deadlock on a critical
  section.
- Every Windows piece:
  - never blocks the game for long: connects time out in 250 ms, sends in 1 s; a dead helper means silence, not
    a hang;
  - reports its interface as available whenever Sommelier is installed, even before the helper is up, because
    these libraries pick a backend once; speech resumes when a helper appears;
  - caps text at 16 KiB, cut on a UTF-8 boundary.

## Prism Orca forwarder

- `win/prism_orca_bridge`: a kernel32-only DLL that Prism loads under Wine as its Orca backend. Every Prism
  version with the backend looks in `prism.dll`'s folder and on the DLL search path, so next to `prism.dll` is
  always right. `sommelier patch` puts it there.
- `win/tests/prism_check.c` loads a given `prism.dll` under Wine and reports the backend it picked (`--expect
  NVDA` or `SAPI` when that is the right one).
- Prism 0.16.6 and later ask an NVDA server which interfaces it has (`RpcMgmtInqIfIds`), a stub in Wine 11 that
  always fails, so they never pick NVDA under Wine and stay on the forwarder. Were Wine to implement it, they
  would pick NVDA (priority 103, above Orca's 100) and reach the NVDA server, which works as well.
- Verified: Against the Storm with the ATS mod, launched from Steam with `--dll winhttp`; BepInEx loaded and the
  mod spoke from the main menu into a settlement. The mod ships 0.18.2, so the test used 0.18.4 in its place.

## NVDA controller client stand-in

- `win/nvda_controller`, one source built as `nvdaControllerClient32.dll` (x86), `nvdaControllerClient64.dll`
  (x64) and `nvdaControllerClient.dll` (both). It replaces the game's copy of the same name; the original is kept
  beside it as `<name>.orig`, and on real Windows every call passes through to it, so a shared game folder still
  works in the Windows VM (untested).
- Exports `nvdaController_testIfRunning` (0 when Sommelier is installed), `speakText` (`S`), `cancelSpeech`
  (`X`), `brailleMessage` (accepted and dropped), `getProcessId`, `speakSsml` (`S` with the markup stripped),
  `setOnSsmlMarkReachedCallback` and `isSpeaking` (always no).
- Tolk, NVGT and BGT look for NVDA's window (class `wxWindowClassNR`, title `NVDA`) before calling the DLL, and
  Tolk looks the moment it has loaded it. A thread started during the load cannot run until the load is over, so
  when user32 is already in the process (always, in a game) the DLL creates a bridge window during its own load,
  on the loading thread. A thread of the DLL's own, which never exits and reads the window's messages, then
  creates the lasting window. The loading thread destroys the bridge on its next call into the DLL, or Windows
  does when that thread exits. The first call waits up to half a second for the lasting window. The DLL pins
  itself in memory. `win/tests/nvda_thread_check.c` loads it on a thread that exits and checks the window
  survives.
- Tests: `win/tests/nvda_check.c`, `nvda_thread_check.c`, `tolk_check.c`.
- Verified from the first line: The Great Cheese Robbery (BGT, x86), Super Liam (NVGT, x64), Tolk in both
  architectures (Civ V Access's x86 build, Crazy Party's x64 one), and Civ V Access inside Civilization V through
  Steam, set up with `sommelier patch`.
- accessible_output2 games (SoundRTS and five others) crashed under Wine before reaching NVDA: the library builds
  a SAPI object through pywin32 at startup, which fails on Wine's type library. Sommelier's SAPI fixes that (see
  SAPI).

## SAPI

`win/sapi`, `sommelier_sapi.dll` (x86 and x64), set up in a bottle by `sommelier bottle`. C, on the client core.

What Wine's SAPI does on its own (Wine 11, measured in a test prefix with the tone voice in `win/tests/sapi`, both
bitnesses):

- Voices: Wine lists a registered engine and makes it the default only through the voice category's
  `DefaultDefaultTokenId` (it ignores HKCU's `DefaultTokenId`). Out of the box the only voice is "Wine Default
  Voice", a token with no engine and no name, so every Speak fails. A prefix update puts it back.
- C++ `ISpVoice`: synchronous and asynchronous speech, purge (stops within 40 ms), rate, volume, and rendering
  into an `SpStream` over memory, resampled, all work. `GetStatus`, events (`SetNotify*`, `SetInterest`), SAPI
  XML (only SSML parses), SpMemoryStream (not registered) and SpFileStream (`BindToFile` not implemented) do not.
- Automation (VBScript `CreateObject`, which is how VB6 reaches it): `Speak` and `Volume` work. The voice list's
  `Count` and `Item`, `Rate`, `WaitUntilDone`, `Status`, `AudioOutputStream`, `EventInterests`, SpFileStream and
  SpMemoryStream fail with "Object doesn't support this action", and connection points (VB6 `WithEvents`) are not
  implemented. Jim Kitchen's Golf creates its voice `WithEvents`; the connection fails and it lets the voice go.
  Wine's `ISpeechObjectTokens` cannot be reached through `IDispatch` at all, and its `ISpeechObjectToken` has
  only `GetDescription`.
- System.Speech (wine-mono's, Microsoft's code): lists the voice, speaks, cancels, honours rate and volume,
  renders to a wave stream. It hosts the engine itself with its own audio output.
- pywin32: Wine builds its SpeechLib type library with widl, which stores the `defaultvalue(NULL)` of every
  `VARIANT *` parameter (ten methods, `ISpeechVoice.IsUISupported` and `DisplayUI` among them) as a `VT_VARIANT`
  value, which pywin32 cannot convert (`GetFuncDesc` raises). With those parameters `optional`, makepy completes.
  A prefix update re-registers Wine's library, and registering a fixed one as a newer version (5.5) does not
  help: Wine's `LoadRegTypeLib` still returns 5.4.
- Speaker or stream: under Wine's SpVoice an engine cannot tell (same format request, and the engine site offers
  nothing else); under System.Speech it can.

So Sommelier keeps Wine's tokens, categories and enumeration and the C++ path underneath, and brings:

- Its own SpVoice (`ISpVoice` and the dual `ISpeechVoice`, `_ISpeechVoiceEvents` through a connection point,
  `Status`, `WaitUntilDone`, `Rate`, `Volume`, `AudioOutputStream`, SAPI XML and SSML with the tags taken out,
  `SPF_IS_FILENAME`), and its own automation objects for the voice list and a voice (`GetVoices`, `Count`,
  `Item`, `For Each`, `GetDescription`, `GetAttribute`, `Id`).
- SpMemoryStream and SpFileStream (a stream written to a file is a WAV file), with `ISpeechAudioFormat` and
  `ISpeechWaveFormatEx`. Both also answer as `ISpStream`.
- An engine (`ISpTTSEngine`, `ISpObjectWithToken`) every Sommelier voice names, for System.Speech, which loads
  engines itself and never touches SpVoice.
- A corrected SpeechLib type library (`win/sapi/typelib`, generated by `make_typelib.sh` from Wine 11.0's IDL and
  checked in, one per bitness) under its own library ID, with SpVoice's event interface, which Wine's IDL leaves
  out. pywin32 generates its bindings from it, and a prefix update cannot put Wine's broken one back.

How it replaces Wine's:

- A COM `TreatAs` key on SpVoice's CLSID (and SpFileStream's), followed by CoCreateInstance, survives a prefix
  update. Wine follows `TreatAs` only in CoCreateInstance, not CoGetClassObject, which its VBScript uses, so the
  classes' own `InprocServer32` names Sommelier's DLL too; a prefix update puts Wine's back there.
- `win/tests/sapi/treatas_check.c` checks `TreatAs`.

How it speaks:

- Each voice has a thread taking its Speak calls in order. Speech to the default output goes to the helper as
  `S` on the render connection, and the thread waits until `Q` says it is over, so a synchronous `Speak`,
  `WaitUntilDone` and the events mean what a game expects. Speech to a stream is rendered (`R`) in the stream's
  format and written into it. A purge sends `X` before anything after it.
- Events: `StartStream` and `EndStream` for each Speak. Sinks in a single-threaded apartment (VB6, VBScript,
  pywin32 by default) are called on their own thread when it next reads its messages, as SAPI does; sinks in the
  multithreaded apartment from the voice's thread.
- The voice and streams aggregate the free-threaded marshaler, as SAPI's do: Prism 0.18's SAPI backend creates
  its voice on one thread and uses it from another. `GetOutputStream` on the default output hands back Wine's
  SpMMAudioOut, whose format Prism reads before it will start. Automation's `AudioOutputStream` on the default
  output is likewise SAPI's audio device, not Nothing: a stand-in with the device's format (22 kHz 16-bit mono),
  which means the default output again when handed back. NVGT's older speech code (Crazy Party) reads
  `AudioOutputStream.Format.GetWaveFormatEx()` unchecked and crashed on Nothing. Wine's SpeechLib has no
  `ISpeechAudio`, so automation reaches it as an `ISpeechBaseStream`.
- The engine under System.Speech gets its format asked with no target when the output is the speakers: it then
  says the text through the helper and returns when `Q` says it is over; otherwise it renders into the stream's
  format. Under Wine's own SpVoice (a bottle where Sommelier's was not put in place) every line is asked for with
  a target, so it is rendered and Wine plays it: the system voice, not the screen reader.
- Not done: word, sentence and bookmark events (no game seen needs them), audio passed to `SpeakStream` for the
  default output, and the rate for speech to the screen reader (it has one rate, the player's).

Tests (`win/tests/sapi`, run in a prefix given `sommelier bottle --dlls win/out <test prefix>`, both bitnesses;
the voice argument is `Sommelier`; they speak aloud):

- `sapi_check.c`: speech to the speakers (synchronous, asynchronous, purge, rate, volume, XML), renders into
  SpStream, SpMemoryStream and SpFileStream, `END_INPUT_STREAM` through a Win32 event, events to sinks in both
  apartments, also after the DLL was freed and loaded again.
- `sapi_check.vbs` (run with `cscript`): voice list, `Status`, `Rate`, `WaitUntilDone`, the default output's
  `AudioOutputStream`, streams, XML.
- `typelib_check.c` walks the type library as makepy does.
- `speech_check.cs` (System.Speech, compiled in the prefix with wine-mono's `csc`, takes a voice name).
- `register_tone.sh` registers the tone voice (`tone_engine.c`, "Spike Tone"), which plays tones.
- `win/tests/say_check.c` says lines and times the waits, then stops one; `--expect unreachable` checks there is
  nothing to wait for without a helper.

Verified: Jim Kitchen's Golf (with DirectX 8 for VB) and Aprone's Castaways say their opening lines; SoundRTS
starts (pywin32 builds its bindings from Sommelier's library; its speech was not driven); Hand of Fate Access's
`HofSapi.dll` (x86) renders card outcomes into a WAV; Prism 0.18.2 picks SAPI and speaks through it, in
`prism_check.c` and in Against the Storm through Steam.

## OneCore

`Windows.Media.SpeechSynthesis`, in `sommelier_sapi.dll` (`win/sapi/onecore.c`), for programs that render with
it, gdaccess first. gdaccess stays as it is.

- gdaccess (`src/tts_onecore.cpp`, `src/voice.cpp`) makes two `SpeechSynthesizer`s, binds one to the first voice
  in `AllVoices()` whose display name contains "Mark" and the other "Zira" (ignoring case), falling back to
  `DefaultVoice()`. It renders each line with `SynthesizeTextToStreamAsync`, reads the WAV back with a
  `DataReader`, then pans and mixes it itself.
- Wine's `AllVoices()` is a stub (empty whatever tokens are registered) and `DefaultVoice()` fails, so
  registering voices cannot help. Wine has no `Windows.Storage.Streams.DataReader` at all.
- Wine's combase finds a WinRT class through `HKLM\Software\Microsoft\WindowsRuntime\ActivatableClassId\<class>`,
  value `DllPath`, one per registry view, and calls the DLL's `DllGetActivationFactory`. Sommelier's DLL stands
  in there. A prefix update points the synthesizer back at Wine's.
- Sommelier provides the synthesizer (activation, the voice, `SynthesizeTextToStreamAsync`,
  `SynthesizeSsmlToStreamAsync`, and on its factory `AllVoices` and `DefaultVoice`), `VoiceInformation`, the
  speech stream (a WAV in memory, 16-bit mono at 22.05 kHz, from `R`; also its own `IInputStream`, whose
  `ReadAsync` fills a caller's buffer), and a `DataReader`, big-endian by default as on Windows, over those
  streams only (any other `IInputStream` gets `E_NOTIMPL`).
- Every asynchronous operation is complete when returned, so `.get()` and `Completed` handlers find the result at
  once. A failed render gives a WAV with no samples, which gdaccess treats as a line for the screen reader.
- `win/tests/onecore_check.c [word] [word]` makes gdaccess's calls through the ABI.
- Verified: four voices, Mark and Zira found by name, each line rendered (Daniel and Samantha) and read back. In
  Grim Dawn through Steam, gdaccess logs "OneCore ready, 4 voices installed" and gives its slots Microsoft Mark
  and Microsoft Zira. Its lines render only in combat; hearing them panned is still to do.

## Voices

- `sommelier bottle` registers SAPI voice tokens named after the usual Windows voices ("Microsoft David",
  "Microsoft Zira", "Microsoft Mark", under the token names Windows gives them) besides "Sommelier", the
  default, and removes "Wine Default Voice", which has no engine. OneCore's voice list is the same tokens.
  Programs pick voices by name, mostly by a word in the display name.
- Each voice passes its name in `R` (Sommelier's passes none). The helper maps it to a Mac voice and rate
  through `~/Library/Application Support/Sommelier/voices.txt` (`mac/Sommelier/Voices.cs`), reread whenever its
  modification time changes, so the mapping changes without touching a bottle.
  - Lines are `Windows name = Mac voice, rate N`; either half may stand alone ("Microsoft Zira = rate 40").
    `#` starts a comment. The rate runs 0 to 100 (`%` accepted), AVSpeech's 0 to 1 as Spoken Content stores it,
    50 normal. Over 100, or a line with no Windows name, is logged ("voices.txt line N is ignored") and skipped.
  - The Mac voice is a name as `sommelier voices` lists it ("Eddy (en-GB)"), a bare name (the one in the Spoken
    Content voice's language when several share it), or an identifier. One that is not installed falls back to
    the Sommelier voice.
  - The installed file maps David to Karen, Zira to Samantha and Mark to Daniel, voices every English Mac has
    (Alex is not installed by default any more). Karen is a woman's voice, which a game expecting David as a man
    would notice.
- Rates: a voice's rate is its voices.txt rate, else that Mac voice's stored Spoken Content rate, else the
  Sommelier voice's rate. The Sommelier voice is the `Sommelier = ...` line's voice and rate, else the Spoken
  Content voice and its rate, else 0.5. macOS stores a rate only for the voice selected in Spoken Content, per
  language (NSUserDefaults suite `com.apple.Accessibility`, key `SpokenContentDefaultVoiceSelectionsByLanguage`),
  so other voices take the Sommelier voice's rate. AVSpeech's scale is steep above 0.5: Samantha at 85 took 1.45 s
  for a sentence that took 4.95 s at 40.
- Distinct voices apply to rendered speech. Speech to the speakers goes to the screen reader, which has one voice.
  When none runs, the system voice speaks with the Sommelier voice and rate (`Voices.ApplyTo`), applied before
  each line once voices.txt or the system voice instance has changed, and logged ("the system voice speaks as
  ...").
- `sommelier voices [--all]` prints each Windows voice's Mac voice, rate and where the rate came from, then the
  installed Mac voices in the Spoken Content voice's language (every language with `--all`).
- Verified against a helper on a test port with its own `HOME`, from a throwaway prefix: Samantha at 40, 50 and
  85 took 4.95, 4.50 and 1.45 s; Daniel at 40 and 50, 5.41 and 4.92 s; David mapped to Daniel with no rate
  followed the Sommelier line's 40, and with that line gone the Spoken Content 85 (1.58 s). Spoken lines switched
  voice and rate with no restart when voices.txt changed.

## NVDA controller server

`win/nvda_server`, `sommelier_nvda.exe` (x64 and x86): answers NVDA's controller interface over RPC in the
bottle, where NVDA would, for callers that never load a DLL Sommelier can replace (Prism builds that pick NVDA,
games' own NVDA DLLs left unpatched).

- Serves the interfaces in NVDA's `nvdaController.idl` (LGPL-2.1; a trimmed copy is in `win/nvda_server`),
  compiled with widl, which has no `[callback]`, so `onSsmlMarkReached` stays an ordinary method in its place and
  the procedure numbers match. `speakText` is `S`, `cancelSpeech` `X`, `isSpeaking` `Q`, `speakSsml` `S` with the
  markup stripped (a synchronous call returns once the line is over, at most a minute); `brailleMessage` is
  accepted and dropped. It speaks on the client core's render connection, one for every game in the bottle.
- Clients look for `NvdaCtlr.<session>.<desktop>` (the oldest, plain `NvdaCtlr`). Wine gives every program
  session 1. The desktop is `Default` for a program run with `wineloader`, as NotProton runs Steam games, and
  `root` for one run with CrossOver's `wine` command, as setup's launchers do. The server listens at `NvdaCtlr`,
  `NvdaCtlr.1.Default` and `NvdaCtlr.1.root` from the start, and adds every other desktop that appears in the
  interactive window station within two seconds.
- `sommelier bottle` copies it into `system32` (64-bit in a 64-bit prefix; 32-bit programs reach it over
  `ncalrpc` too) and runs it with `--install`, making it an auto-start service. Wine's `services.exe` starts
  auto-start services whenever a prefix starts, before the first program, and the server listens before it
  reports itself running, so it is up before any game with nothing in launch options or the game folder. Wine
  counts a service as a system process, so it never keeps a prefix running. It comes back after `wineserver -k`.
- While a prefix starts, the service manager briefly refuses to start a service (`ERROR_SERVICE_DATABASE_LOCKED`),
  and an older copy just removed stays marked for deletion until its process exits; `--install` retries through
  both for up to ten seconds.
- It reaches the helper on the default port only: a service gets the service manager's environment, not a
  game's, so `SOMMELIER_PORT` set for one game does not reach it.
- It does not create NVDA's window; Tolk, BGT and NVGT get that from the patched DLL. Whether a service's window
  would be visible to games is untested.
- Tests: `prism_check.c --expect NVDA` with a Prism build that picks NVDA, and `nvda_check.c` with a game's own
  NVDA client, in a prefix given the server by `sommelier bottle`.
- Verified: Bits and Chips' and Eliza Access's `prism.dll` pick NVDA and speak; unpatched NVDA clients speak
  through it (The Great Cheese Robbery's 32-bit, Super Liam's 64-bit, Ball Bouncer's newer one with
  `speakSsml`); Bits and Chips itself, started right after `wineserver -k`, reads its main menu.

## sommelier-run

- `sommelier-run [--dll winhttp,version,...] <game command>` starts the helper, then runs the game. `--dll` adds
  matching `name=n,b` entries to `WINEDLLOVERRIDES`, after any already set, so Wine loads the game's own copy
  first (mod loaders that proxy a system DLL: Doorstop's `winhttp.dll`, a proxy `version.dll` or `winmm.dll`).
- NotProton passes that variable on through its `open --env` launch (adding its own entries before and after), so
  no registry fallback is needed. `win/tests/override_check.c` (with `test_proxy.c`) checks the override takes in
  both bitnesses.

## sommelier patch and unpatch

`sommelier patch [--add-nvda] <game folder>`:

- Puts a forwarder of the matching bitness next to every `prism.dll` with an Orca backend, and says how a Prism
  that cannot reach it speaks instead: 0.18.0 to 0.18.2 through SAPI; the Prismatoid build (known by its hash)
  and builds with no Orca backend (neither "Orca" nor "orca_bridge" among their strings) through the NVDA server.
- Replaces every NVDA controller client with the stand-in of the same name and bitness, keeping the original as
  `<name>.orig`. `--add-nvda` adds the stand-in next to the exes when the game ships none (BGT and NVGT games).
- Names the DLL overrides it sees a need for (a proxy `winhttp.dll`, `version.dll`, `winmm.dll` next to an exe)
  and prints launch options that set them.
- Lists what it changed in `sommelier-patch.txt` in the game folder, saving the list before each file it touches,
  so a patch that stops partway can still be undone. Patching again refreshes the DLLs and redoes a replacement a
  game update undid. `sommelier unpatch` puts every original back and removes the list. Sommelier's DLLs carry
  the string `SOMMELIER-DLL`, which is how both tell them from the game's.

## sommelier bottle

`sommelier bottle [--remove] [--dlls <folder>] <bottle>`: a CrossOver bottle's name, a prefix folder, or a Steam
game's compatdata folder.

- Copies `sommelier_sapi.dll` into `system32` (64-bit) and `syswow64` (32-bit) and runs each bitness's
  `regsvr32`; `DllRegisterServer` does the rest in that registry view (classes, `TreatAs`, `InprocServer32`,
  SpMemoryStream, the type library, the voices and default voice, OneCore's `DllPath`s). Installs the NVDA server,
  stopping an older copy first.
- Wine runs from CrossOver, or for a Steam game's prefix from NotProton's runner, so a prefix only ever sees the
  Wine that runs it. NotProton's runner is under `~/Library/Application Support/notproton/runners/` (its
  `CrossOver/bin/wineloader`).
- `--remove` removes the service and server, unregisters and deletes the DLL, and has Wine's SAPI register itself
  again, its voice included.
- A prefix update (`wineboot -u`, which a CrossOver update runs) keeps the voices, the default voice, `TreatAs`,
  SpMemoryStream, the type library and `DataReader`, and puts back Wine's `InprocServer32` for SpVoice and
  SpFileStream, Wine's `DllPath` for the synthesizer, and "Wine Default Voice". C++, VB6 and pywin32 programs
  still get Sommelier's SpVoice then; VBScript and OneCore programs need `sommelier bottle` again.

## sommelier setup

For a Steam game, `sommelier setup [--remove] [--steam <folder>] <name or app id>`:

- Finds the game through `libraryfolders.vdf` and its `appmanifest_<id>.acf` (name, install folder); a name
  matches without regard to case and must match one game only.
- Needs the prefix, `compatdata/<id>/pfx` in the game's library, which NotProton makes on the first launch. With
  none, it says to set the game to NotProton and launch it once. A game Steam runs natively on the Mac is out.
- Reads the launch options from the signed-in account's `localconfig.vdf` (the only account under `userdata`, or
  the one `loginusers.vdf` marks most recent), under `UserLocalConfigStore`, `Software`, `Valve`, `Steam`, `apps`,
  the app id, `LaunchOptions`.
- Patches the install folder and gives the prefix SAPI, OneCore and the NVDA server with NotProton's Wine,
  always: a prefix belongs to one game, it costs a DLL copy and registry entries, and which games fall back to
  SAPI cannot be told from their files.
- Launch options: `sommelier-run`, with the overrides patch found, goes in front of the current options, after
  any leading `NAME=value` settings. Options already naming `sommelier-run` keep it with `--dll` brought up to
  date (gaining, never losing); options with no `%command%` are game arguments and go after it; options already
  right are left alone.
- With Steam running (`steam_osx`) the new options go on the clipboard with instructions to paste them in the
  game's Properties, since Steam rewrites its config when it quits. With Steam closed it changes that one value in
  `userdata/<account>/config/localconfig.vdf`, every other byte as Steam wrote it (or adds the key, or the game's
  block, in Steam's layout), after copying the file to `localconfig.vdf.sommelier-backup`.
- `--remove` takes `sommelier-run`, its options and any `SOMMELIER_` settings out of the launch options; options
  left as only `%command%` and arguments go back to the plain arguments, or nothing. Then it unpatches the folder
  and runs `sommelier bottle --remove` on the prefix.

For a game outside Steam, `sommelier setup [--remove] [--bottle <name>] [--add-nvda] <game exe> [-- arguments]`:

- A game can be anywhere: the launcher runs it from its own folder by its full Mac path, which Wine reaches
  through its `Z:` drive, so nothing depends on a games folder. Paths with spaces, quotes or apostrophes are quoted
  for the launcher's shell script.
- A game installed into a CrossOver bottle (its exe under `~/Library/Application Support/CrossOver/Bottles/<name>/
  drive_c`) is set up in that bottle, where its installer left what it needs, unless `--bottle` names another.
- Setup and `sommelier patch` change everything under the game's folder, so they refuse a folder that holds more
  than one game's files: the home folder, Desktop, Documents, Downloads, Applications, Library, a disk's top
  (`/`, `/Volumes/<disk>`), and a Windows drive's `drive_c`, `Program Files`, `Program Files (x86)`, `windows` or
  `users`, a Windows user's Desktop, Documents or Downloads inside a bottle, and `/Users` and `/Users/Shared`. The
  player moves the game into a folder of its own.
- Uses one shared CrossOver bottle, "Sommelier Games", made with `cxbottle` (Windows 10, 64-bit) the first time,
  and gives it SAPI, OneCore and the NVDA server. It does that again whenever the bottle's copies differ from the
  installed ones, SpVoice's `InprocServer32` in either registry view no longer names Sommelier's DLL, or the
  service is missing.
- Patches the game's folder. The NVDA stand-in goes next to the exes only with `--add-nvda`: a BGT or NVGT game
  that ships no NVDA client was never given screen reader speech by its author, and SAPI works for its voice.
- Visual Basic 6 games need what Wine lacks: the VB6 runtime (`msvbvm60.dll`, for a program that imports it) and
  DirectX 7 and 8 for Visual Basic (`dx7vb.dll`, `dx8vb.dll`, for a program holding the class ID of `DirectX7`,
  `{E1211353-8E94-11D1-8808-00C04FC2C602}`, or `DirectX8`, `{E7FF1300-96A5-11D3-AC85-00C04FC2C602}`; VB6 keeps
  the classes it creates in binary, and no exe names the DLLs). Wine has no VB6 runtime and no `dx7vb.dll`, and
  its `dx8vb.dll` cannot create `DirectX8`. DirectX for VB the bottle lacks is copied into `syswow64` from the
  game's own copy and registered; a game that ships none gets a warning naming the file to add. Among the audio
  games surveyed, DirectX 7 is in Castaways, Lunimals and Swamp; DirectX 8 in Castaways 2 beta, Paw Prints,
  Preludeamals, Rettou, Swamp and the Kitchen's Inc games; Jim Kitchen's games ship neither DirectX nor the runtime.
- The VB6 runtime goes into every bottle setup uses, game or not (`Extras.cs`): the game's own copy if it ships
  one, otherwise `msvbvm60.dll` unpacked with CrossOver's `cabextract` from Microsoft's VB6 SP6 runtime update
  (`VB6.0-KB290887-X86.exe`). Microsoft took that down; the Internet Archive's copy is fetched by its `id_` address,
  which returns the file rather than the archive's page (winetricks uses the same copy), and checked against its
  SHA-256. Only `msvbvm60.dll` is placed: the update also carries old `oleaut32`, `olepro32`, `asycfilt` and
  `comcat`, which Wine has its own of.
- A VB6 game's ActiveX controls (every `.ocx` it ships: Swamp's `MSINET`, `MSWINSCK`, `MSCOMM32`; Paw Prints'
  `COMDLG32`) are copied into `syswow64` and registered there, as the games' own batch files and `Checkup.exe` do.
  Unregistered, Swamp stops at a dialog asking for `Checkup.exe`. A control already in the bottle (Wine's own or
  an earlier game's copy) is left as it is. Paw Prints names `MSWINSCK.OCX` without shipping it: it works once
  another game has put it in.
- A .NET Framework program (managed code in the exe, or an exe whose `.config` names a `supportedRuntime`: A Hero's
  Call and Tactical Battle start the runtime from a small native stub) gets Microsoft's .NET Framework 4.8 in its
  bottle the first time, for every game there. Wine Mono, CrossOver's stand-in, fails some: A Hero's Call's stub
  finds no command line and stops with an IndexOutOfRangeException in `SetWorkingDirectory`. The steps are
  winetricks' `dotnet48`: wait for the bottle's server to stop (a running game refuses it), take out Wine Mono's
  registration (CrossOver's bottles list "Wine Mono Windows Support" as installed; if 4.0 then fails, `wineboot -u`
  puts it back, as checked), run Microsoft's 4.0 installer under Windows XP and the 4.8 one under Windows 7 (each with `fusion`
  builtin; the bottle's own version comes back after), set `mscoree` native and `OnlyUseLatestCLR` (a program asking
  for 2.0 gets 4.8). About 120 MB from Microsoft (a download that breaks off is tried twice more; the installers
  wait in `~/Library/Caches/Sommelier` until used, then are deleted), about 900 MB in the bottle, several minutes.
  The installers' own output (every file they unpack) is kept out of setup's.
  `HasDotNet48`: a real `clr.dll` and the registry's 4.8 version (Wine Mono claims 4.7.2). CrossOver's catalog lists
  4.8 only for 32-bit bottles (4.7.2 for 64-bit); it installs and runs in a 64-bit one. If it fails, the game is
  still set up, a warning says so, and setting up again tries again. Under 4.8, Three-D Velocity starts as on Mono,
  and System.Speech (`speech_check.cs` built with Microsoft's `csc`, both bitnesses) passes every step through
  Sommelier's voices.
- Writes `<exe name>.app` next to the exe, which opens from Finder or Spotlight. Its program is a shell script
  running `sommelier-run`, then CrossOver's `wine --bottle <bottle> --wait-children` from the game's folder with
  the exe's Mac path and the arguments given to setup. CrossOver's `wine` replaces `WINEDLLOVERRIDES` with its own
  `--dll` option, so the overrides go there. The game runs in place, so saves stay with it.
- Says what it cannot do rather than guessing: anything else a game needs outside speech is the player's to
  install. One setup per program wanted.
- `--remove` deletes the launcher and unpatches the folder unless another launcher there uses it; the bottle
  stays.

Testing: `--bottle <test bottle>` with copies of games, and `--steam <folder>` against a Steam folder made for the
test, with `SOMMELIER_STEAM_RUNNING=0` or `1` standing in for whether Steam runs.

Verified:

- In a fresh test bottle, from copies, each opened from its launcher: Paw Prints (the VB6 runtime downloaded and
  unpacked; its window opens), Swamp (DirectX 7 and 8 and its three controls registered; set to SAPI, it loads and
  says its welcome line; unregistered it stops at its `Checkup.exe` dialog), A Hero's Call (.NET 4.8 installed by
  setup, about five minutes in all; main menu spoken), and setting up a .NET game while another game runs in the
  bottle refused after half a minute with nothing changed.
- In a test bottle, from copies, each opened from its launcher: Castaways (its runtime and DirectX 7 from its own
  folder; its settings file removed so it picks SAPI), Golf (a warning about `dx8vb.dll`, then set up again with
  Swamp's copy in its folder), The Great Cheese Robbery, and Bits and Chips (through the NVDA server, once it
  listened at the `root` desktop). A proxy `winhttp.dll` loads native-first from a launcher. `--remove` left each
  folder as the original.
- Placement, in a test bottle: The Great Cheese Robbery from a folder named with an apostrophe, parentheses and an
  accent spoke its welcome line from its launcher; a copy under the bottle's `Program Files (x86)`, set up with no
  `--bottle`, was set up in that bottle and connected; an exe straight in `Program Files (x86)` or in Downloads,
  and `sommelier patch` on Downloads, were refused with nothing changed.
- Against a test Steam folder with a copy of the real `localconfig.vdf`: Against the Storm's options and Grim
  Dawn's own `sh -c` wrapper stay as they are; a game with no entry gets one, the only change to the file;
  `--remove` leaves Grim Dawn's wrapper alone and Against the Storm's empty, and Grim Dawn set up again is byte for
  byte as before; with Steam running the file is not touched; a name matching two games lists them; a game with
  no prefix gets the NotProton steps.
- Against the Storm itself: `setup --remove`, then `setup`, launched through Steam, said "Main menu", "Play,
  button".

## sommelier install

`sommelier install [--bottle <name>] <installer or archive>` installs a Windows game without the installer's
windows, which a player cannot use (VoiceOver cannot read Wine's windows, and no Windows screen reader runs there),
then sets it up as `sommelier setup <exe>` does.

- What the file is: a Windows Installer package by extension or OLE header; Inno Setup when `innoextract --info`
  accepts it (its name, `Inspecting "Manamon"`, names the folder), or, as innoextract 1.9 reads Inno Setup only up
  to 6.2, when the first 64 MB hold "Inno Setup Setup Data (" or the loader's manifest description "Inno Setup"
  (such a one runs silently, but cannot be unpacked); NSIS, 7z, RAR, zip or cab by the archive
  `Type` that `7zz l -slt` gives (a self-extracting archive counts as an archive). Anything else (a plain program,
  InstallShield, Wise, a custom installer) is refused, saying why, and nothing is run.
- Installers run in the bottle ("Sommelier Games", made if needed) with CrossOver's `wineloader`: Inno Setup with
  `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /SP- /DIR=C:\Program Files (x86)\<name>`, NSIS with `/S`, a package
  with `msiexec /i <path> /qn /norestart` (C:\ when the file is in this bottle's drive_c, Z:\ otherwise). NSIS reads `/D=` only unquoted and Wine quotes an argument with a
  space, so NSIS and Windows Installer go where they like, and the files they wrote say where: everything outside
  `C:\windows` whose change time is newer than a marker made before (`find -cnewer`; installers keep the files'
  modification times, so a reinstall would look like nothing). The folder is the one holding every new program
  outside Temp.
- Watching it: every 2 seconds, the on-screen windows (`CGWindowListCopyWindowInfo`, owner and size, which need
  no permission) of this bottle's Wine processes that started since. Wine's processes all have launchd as parent;
  they are found by command (a Windows path, or `start.exe`) and tied to the bottle by the files they keep open in
  its wineserver's folder, `/tmp/.wine-<uid>/server-<device>-<inode>/` (the prefix's, in hex; `lsof -Fn`), so a
  game running meanwhile in another bottle or a Steam prefix is left alone. A window over 50 by 50 points there
  for three checks running is a question no one can answer (Inno keeps a 1 by 1 one): the installer and its new
  processes outside `C:\windows` are killed. A window from a program the install just wrote (outside Temp, change
  time after the marker) is the game, started by the installer at its end, and is just closed; so is such a
  program still running a second after the installer exits. An hour is the limit.
- When it asked, timed out, failed, or left no program: an Inno Setup installer is unpacked with innoextract (its
  `app` folder) and an NSIS one with 7-Zip (`$INSTDIR`, or the top folder without `$PLUGINSDIR` and other
  `$` folders), into the same folder (Inno's /DIR one, as a reinstall would; an NSIS one's own default, or a new
  `Program Files (x86)\<name>`, " 2" and on when taken). A Windows Installer package is not unpacked
  (`msiexec /qn` does not ask).
- Archives are unpacked into a work folder in the bottle, then moved to `C:\Program Files (x86)\<name>` (the
  folder the archive keeps everything in, else the file name without "setup", "installer" and the like; " 2" and
  on when taken). An archive with no program but an installer (an .exe named with "setup" or "install", a `.msi`,
  or a lone program that turns out to be an Inno Setup, NSIS or Windows Installer one) has that installed instead,
  once, under the archive's name unless the installer names the game; one with no program at all is refused and
  nothing is kept.
- The game's program: the one the new Start menu or desktop shortcuts point at (the `.lnk`'s LinkInfo local path),
  else among those, or among the folder's programs that are not uninstallers, setups, updaters, crash reporters
  or runtimes' installers, the one named like the game or its folder (letters and digits compared), else the one
  nearest the top. When more than one is left it lists the folder's programs and returns 3; the app opens a file
  chooser there.
- Output for the app: "Installed into <folder>." and "The game's program is <exe>.", then setup's own lines.
- innoextract and `7zz` come from the payload's `tools`, or from Homebrew when the helper runs from the source tree.
- Verified in a home of its own: Manamon's demo (Inno Setup 5.5, 300 MB) installed in 53 seconds with no window,
  rpg.exe chosen by its shortcut, set up, and it spoke through Sommelier (its BGT build takes about four minutes to
  load its sounds under Rosetta, as it would from any install). Test installers made with `makensis` and `wixl`
  (msitools): a plain NSIS one installed into its own default folder and its game was picked by its shortcut
  among two; one asking a yes-or-no question was stopped within 8 seconds and unpacked; a package installed
  where it chose; a zip was unpacked into the folder it holds; a zip holding only an NSIS setup.exe installed
  that, over an earlier install of it; a plain program was refused.

## sommelier uninstall

`sommelier uninstall --yes [--steam <folder>]` takes Sommelier out of everything it set up, then deletes its
files. Without `--yes` it says what it would do and changes nothing.

- Refuses, before changing anything: while a game runs with Sommelier (a `listening-*` marker refreshed in the
  last 10 seconds); while Steam is open when any account's launch options name `sommelier-run`; and when
  games.json cannot be read (`Games.Load(strict: true)`), since a game it lists could be missed.
- Steam, on its own rather than through `setup --remove` (which knows only the last signed-in account and installed
  games): `sommelier-run` comes out of every game's launch options in every account's `localconfig.vdf`, installed
  or not, other options kept (`LaunchOptions.Remove`); each installed game's patched folder is unpatched; every
  prefix in every library's compatdata with Sommelier's SAPI or NVDA server gets `bottle --remove`.
  `games --json` reports `steamOptionsNameSommelier` so the app knows to ask about Steam.
- Then each game in games.json (`Setup.RemoveExeGame`: a game whose folder is gone just leaves the list), and every
  CrossOver bottle with Sommelier's pieces, however it got them. A prefix with no Wine to run it is left with a
  note, not counted as a failure.
- Only when all of that worked, and no game has started meanwhile: Steam's `localconfig.vdf.sommelier-backup`
  files, the log, `~/Library/Caches/Sommelier`, `~/Library/Application Support/Sommelier` (settings included; the
  helper runs from it, which macOS allows), and last the `~/.local/bin/sommelier` link when it points there (and,
  when that leaves `~/.local/bin` empty, the folder and the exact lines `link-command.sh` added to `~/.zprofile`).
  A failure before that keeps the files, since what is left still points at them, and running it again picks up
  where it stopped; a failure while deleting says what is left to delete by hand.
- Stays: games, saves, the bottles (the "Sommelier Games" bottle is named in the output, as it holds games'
  Windows-side settings), and what setup put in a bottle for its games (VB6 runtime, controls, .NET 4.8). A folder
  patched by hand with `sommelier patch`, outside setup, is not known to it.
- Verified in a home of its own (`HOME` pointing at a scratch folder, which the app honours too) with a test Steam
  folder: two accounts with none marked last signed in, a set-up game in both, a game not installed in one with
  its own prefix, another game's own options, and a game outside Steam in a test bottle, patched. No `--yes`, a
  broken games.json and Steam "open" each changed nothing; then every `sommelier-run` was gone with `-windowed`
  kept, the folders as before, all three prefixes with Wine's SAPI back, `.zprofile` without its lines, and no
  Sommelier files.

## The app

`mac/App`, a Swift package (no Xcode project), AppKit with standard controls, built by `mac/build-app.sh` into
`dist/Sommelier.app`, bundle id `com.rashadnaqeeb.sommelier`, arm64, macOS 14 or later. It is a window over the
helper: everything it shows comes from `sommelier games --json` and `sommelier voices --json`, and everything it
does runs a `sommelier` verb, so the command line and the app never disagree. Its layout follows Loadstone's.

- On opening, it compares the payload it carries (`Contents/Resources/payload/version`) with the installed
  `version` and runs the payload's `install-payload.sh` when they differ or the helper is missing. Launch options
  and launchers point into Application Support, so they keep working when the app moves or updates. A copy run
  outside a built app (`swift run`) carries no payload and uses what is installed.
- One window, one page at a time, swapped in place (`MainWindow.show`), with a status line under it:
  - Games (`GamesPage`): a one-column table labelled "Games", a row per game ("Grim Dawn, Steam, needs
    updating"), focused on opening. Details (the default button, so Return opens the selected game), Add a
    Non-Steam Game (an open panel for an .exe; a game already listed opens its page), Install a Game from Windows
    Installer (an open panel for an installer or archive, then `InstallPage`), Voices, Refresh.
  - Installing (`InstallPage`): a heading, a sentence, the Activity log (focused while `sommelier install` runs)
    and Back. Done: the game's page, announcing that it is installed and set up. Exit 3: a file chooser opened on
    "Installed into" folder, and the chosen program's page, not set up yet. A failure: an alert with the
    helper's error, and Back. A file opened with the app (Finder's Open With, or dropped on its icon; the
    Info.plist declares Windows programs, packages, zip, 7z and RAR as an Alternate handler, so it never becomes
    their default, and imports `com.microsoft.msi-installer`, which macOS does not declare) goes here too, after
    the payload is installed.
  - A game (`GamePage`): Back (Escape), its name, a sentence for its state, its folder or program with Show in
    Finder, a Steam game's launch options, a non-Steam game's NVDA checkbox (`--add-nvda`), an Activity log the
    helper's output is appended to, and Set Up (titled Set Up Again, Update or Finish Setup by state), Remove (after
    a confirmation) and Play (`steam://rungameid/<id>`, or the launcher). On opening, the state is announced.
  - Voices (`VoicesPage`): a table of Windows voices ("Microsoft David: Karen, speed 85"); for the selected one a
    Mac voice pop-up (the default first, then the Spoken Content language's voices, or every language with the
    checkbox), an Own speed checkbox and a 0 to 100 slider, and Try It, which speaks a sample with
    AVSpeechSynthesizer at that voice and rate. Each change runs `voices --set` at once (the slider after 0.4 s
    still), so games pick it up from their next line.
- While the helper runs, every page control is disabled except the focused one, so focus never jumps (Loadstone's
  rule); actions check `busy`. Results are announced (`NSAccessibility` announcement) and put in the status line;
  a failure also opens an alert with the helper's error text, its "sommelier: " prefixes taken off.
- A label beside a control with the same name is kept out of the accessibility tree (`UI.caption`), so it is not
  read twice.
- Steam games: the helper writes launch options only while Steam is closed. When Steam is open, setup and removal
  ask first: Quit Steam and Continue (terminates Steam by bundle id `com.valvesoftware.steam`, waits up to a
  minute for it to exit, runs the helper, opens Steam again), Copy Launch Options Instead (the helper's clipboard
  path; nothing is written to Steam, so the helper's "Steam is running" instruction is shown in an alert and the
  status says to finish in Steam), or Cancel. Steam's Properties window is hard to use with a screen
  reader, which is why quitting is offered first.
- Menus: Sommelier (About, Install Command-Line Tool, which runs `link-command.sh`, Uninstall Sommelier, Hide,
  Quit), Edit, Window, Help (Open Sommelier's Log, Open voices.txt).
- Uninstall Sommelier asks first ("Are you sure you want to uninstall Sommelier?", saying what goes and what
  stays). Uninstall is marked destructive and is not the default button, so Return does nothing; Escape cancels.
  Then `UninstallPage`: a heading, a sentence, the Activity log (focused while it runs), Back and Quit. It asks to
  quit Steam (and opens it again after) only when a Steam game's launch options name `sommelier-run`, runs
  `sommelier uninstall --yes`, and on success moves the app to the Trash (not a copy run outside a built app),
  stops AppKit saving the window's place and state, greys out the menu items that act on Sommelier's files and
  focuses Quit; quitting then removes the app's defaults, its preferences file and saved state. A failure or a Cancel says so and
  enables Back; nothing more is deleted.

The helper's verbs for it:

- `sommelier games --json [--steam <folder>]`: `steamFound`, `steamRunning`, and `games`, each with `kind`
  (`steam` or `exe`), `id` (app id or exe path), `name`, `folder`, `state`, and for Steam `launchOptions`, for
  others `exe`, `args`, `addNvda`, `bottle`, `launcher`.
  - Steam games are the installed ones in every library, without Steamworks Common Redistributables (228980) and
    without games Steam runs natively: one with no prefix is listed only when an .exe is within two levels of its
    folder and no .app is.
  - States: `set-up` (launch options name `sommelier-run` and the prefix has the SAPI DLL, and `Bottle.IsCurrent`
    holds), `outdated` (set up, but `IsCurrent` fails: an older Sommelier, or a CrossOver update undid part),
    `partly` (some of setup is there), `needs-first-launch` (no prefix), `not-set-up`, and for games outside Steam
    `missing` (the exe is gone).
- Games outside Steam are the ones in `~/Library/Application Support/Sommelier/games.json`: `setup` records the
  exe, its arguments, `--add-nvda` and the bottle when it succeeds, and `setup --remove` takes it out once the
  removal succeeds. An entry that cannot be read is skipped; a file that cannot be read at all is copied to
  `games.json.unreadable` before anything is saved over it.
- A Steam file that cannot be read (Steam may be halfway through writing one) leaves the Steam games out with the
  reason in `steamProblem`, which the app shows under the list; the games outside Steam are still listed.
- `removable` says whether something of Sommelier's is there to take out, whatever the state (a Steam game with
  no prefix can still have launch options or a patched folder to remove).
  `sommelier games --forget <exe>` takes one off without touching anything else (for a game whose exe is gone).
- `sommelier voices --json`: `file`, `systemVoice`, `systemLanguage`, `voices` (each Windows voice: `name`,
  `setVoice` as an identifier, `setVoiceInstalled`, `setRate`, and as it speaks `voiceId`, `voiceName`, `rate`,
  `rateFrom`), and `installed` (`id`, `name`, `language`, `primaryLanguage`, `listed`).
- `sommelier voices --set <Windows voice> [--voice <Mac voice>] [--rate <0 to 100>]` rewrites that voice's line in
  voices.txt and keeps every other line; an empty value takes that part out, and a line left with neither is
  removed. A new voice is written as `sommelier voices` lists it ("Karen (en-AU)"); a voice already in the line is
  kept as written, installed or not, when only the rate changes. Each process writes through a temporary file of
  its own, and the app sends its changes one at a time, in order.

Signing (`build-app.sh`): every Mach-O file in the payload (the .NET runtime's dylibs, Prism) is signed with the
Developer ID, the hardened runtime and a timestamp, then the helper with `helper.entitlements` (`allow-jit` and
`allow-unsigned-executable-memory` for .NET, `disable-library-validation` because Prism loads screen readers'
plugins signed by their own developers), then the app. The zip is notarized with the `notary` keychain profile,
stapled and zipped again into `dist/Sommelier-<version>.zip`. `--no-notarize` skips the upload. The payload's
Windows files are data to codesign and the notary service.

Testing the app: `open -g dist/Sommelier.app` opens it without taking focus (it never activates itself), and the
accessibility tree can be read and driven with System Events (`click button "Details" of window 1`) or a small
AXUIElement dumper, which shows what a screen reader gets. Test setup and removal on a game copied into a
throwaway CrossOver bottle (setup uses the bottle it finds the game in), never on real games.

Verified: the tree reads as described above (every control named, captions hidden, focus on the list or the
primary button); Set Up Again on a test game in a test bottle narrated into the activity log and kept focus on
its button; Remove asked, removed the launcher, unpatched the folder, took the game off games.json and returned to
the list; `voices --set` wrote, replaced and removed lines and refused a rate over 100 and an unknown voice. The
Steam path (quitting and reopening Steam) has not been run against a real game. Uninstall, in a home of its own
(`open -n -g --env HOME=<folder>` on a copy of the app): the dialog reads as above with no default button, Cancel
left everything, Uninstall narrated, removed the test game and bottle's pieces and the files, trashed the copy,
greyed out Install Command-Line Tool and Uninstall Sommelier, and focused Quit. Install, opening a test zip
with the app in the background (`open -n -g --env HOME=<folder> -a <app> <file>`): it installed, set up, and
showed the game's page with "installed and set up" in the status; a plain program reached the failure alert, and
an installer that asks reached the file chooser (read with `sample`, as System Events lost its accessibility
access partway). Menu items of an app in the background do nothing when clicked through System Events: activate it
first (`set frontmost to true`). And look the process up by a fixed pid: `pgrep -f` inside `do shell script`
also finds its own shell.

## Control and fn keys in games

When helping someone set up Sommelier, tell them about this without waiting for them to run into it, and again
whenever a player says Control + arrows, or Control + Home, End, Page Up or Page Down (fn + Control + arrows on a
Mac keyboard), do nothing in a game under Wine:

- Tell them it is a problem with Wine on macOS, not with Sommelier, the game or its mod: macOS keeps those keys for
  Mission Control, Spaces and window tiling unless the app in front claims them first, as Mac apps and virtual
  machines do, and Wine does not. Changing System Settings alone would cost them those Mac shortcuts everywhere.
- Tell them the solution: Karabiner-Elements rules that, only while a Wine program is in front, hand those keys to
  a small background app of their own, WineKeys, which sends them straight to the game. Mac apps keep every
  shortcut, and nothing changes in any bottle or prefix. It needs Karabiner-Elements and Accessibility permission
  for WineKeys.
- Ask whether they are interested in setting it up. Only if they are, build it with them by following
  `docs/wine-keys.md`, which has the causes, the full rules and source, the setup, and how to check it. Sommelier
  does not ship it.

## Still to do

- Listen to gdaccess's positional voices in Grim Dawn combat.
- Check voiceunder's damage numbers and Wrath Access's positional speech.
- Maybe, only if cheap: JAWS COM for the Kaldobsky games (they could use it instead of SAPI), braille through the
  screen reader, and a Loadstone target that installs into a CrossOver bottle from the Mac.

## Prior art

Surveyed in November 2026.

- SpeechBridge (Doll-Eye, MIT): the same goal on the Mac through CrossOver and NotProton, speaking with VoiceOver
  (now through TurnOver). Stand-ins for Tolk's System Access (`SAAPI64.dll` in `system32`), NVDA's DLL, the Unity
  Accessibility Plugin's `WindowsTTS.dll`, a SAPI engine and a bare SpVoice, Prism (through a fake ZDSR), and
  Ren'Py (`RENPY_TTS_COMMAND`). Fire and forget: no waits, events, streams, rendering or scripting interface.
- wine-access (Stormux, LGPL-2.1), for the Cthulhu screen reader on Linux: an NVDA controller server in the
  prefix (the model for Sommelier's), and a hook catching `UiaRaiseNotificationEvent`, which Wine drops.
- Linda's Wine bridge (no licence), nvda2speechd, tolk2spd and VoxDeck: NVDA, Tolk and SAPI engine stand-ins on
  Linux and Android.

Not taken:

- A System Access stand-in in `system32`: Tolk tries NVDA first, and most Tolk games ship their own `SAAPI32.dll`
  or `SAAPI64.dll`, which loads first. SpeechBridge needs it for Diablo IV, whose protection kills the game when a
  DLL loads from outside `system32` and `syswow64`.
- Catching UIA notifications: a patched Prism prefers the Orca forwarder, and 0.18.0 to 0.18.2 reach SAPI.
- `WindowsTTS.dll`: the games using the plugin (Bits & Bops, Rhythm Doctor, Blind Drive) have Mac versions, where
  it uses VoiceOver, and on Windows it tries NVDA first.
- Ren'Py: the games have Mac versions, and the Mac Ren'Py SDK usually runs a Windows download.
- Prism through a fake ZDSR: SAPI covers those builds, and a 32-bit Prism crashes probing for ZDSR.
- VoiceOver through a raw Apple event: the screen reader is reached through its Prism plugin. VoiceOver is not
  retested; its path is unchanged.
