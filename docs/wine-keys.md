# Control and fn keys in Wine games: a guide for agents

Sommelier does not ship this. It is a recipe for an agent helping a player whose Windows games under Wine
(CrossOver, NotProton, Sommelier's launchers) never get Control + arrows, or Control + Home, End, Page Up and
Page Down, which many games and their accessibility mods use. Build it on the player's Mac with them, from what
is below, and explain each permission it asks for.

## Symptoms

- Control + arrows do nothing in the game. Control + left and right move between Spaces; Control + up opens
  Mission Control.
- On a Mac keyboard, Control + Home and the rest are fn + Control + arrows. In the game they do nothing, and the
  game window is snapped to half of the screen, which a blind player cannot see.
- The same keys work in Mac apps and in a Windows virtual machine.

## Causes (each one checked with a key logger; see Diagnosis)

- Mission Control and Spaces own Control + arrows (System Settings, Keyboard, Keyboard Shortcuts, Mission
  Control). The window server acts on them before any app sees them.
- macOS 15 and later own fn + Control + arrows for window tiling (left, right, top and bottom halves). A plain
  AppKit test window loses them in the same way: macOS offers them to the window's key equivalents first, and
  only an app that claims them there keeps them. Mac apps and virtual machines claim them; Wine does not, so the
  game gets only the Control.
- Not workable: overriding the tiling shortcuts for Wine alone with `NSUserKeyEquivalents` (Wine has no bundle
  ID, and neither the "wine" nor the game's process name took). Wine's `RightCommandIsCtrl` registry setting plus
  a Karabiner rule sending right Command + the key does work, but has to be set in every prefix.

## The fix: Karabiner rules and a small agent

Karabiner-Elements swallows these keys while a Wine program is in front and hands each to WineKeys, a background
app, with `send_user_command`. WineKeys posts the key straight to the Wine process with `CGEvent.postToPid`,
which skips the window server's shortcuts. Mac apps keep every shortcut, and nothing is set in any prefix.

Details that each fixed a real failure:

- Recognising Wine in front. Karabiner's `frontmost_application_if` has to match all of:
  - Wine's loader, `.../lib/wine/<arch>/wine` (CrossOver's Wine started directly, NotProton's runners);
  - the link CrossOver's `wine` command makes under the game's own name, `.../winetemp-<...>/<game>.exe`, which is
    how games started by Sommelier's launchers appear;
  - NotProton's launcher (`com.notproton.launcher.<app id>`) and Sommelier's launchers
    (`local.sommelier.launcher.<name>`), which macOS can report as the front app instead of the game.
- Where to post. The front app when it is Wine; otherwise the Wine process with the topmost ordinary window.
  Not just the topmost window's owner: Steam's overlay puts a Steam Helper window over the game.
- Control. Karabiner normally lifts a rule's mandatory modifiers and presses them again around its output, and a
  screen reader takes that press as a reason to stop speaking. Starting each rule's output with `vk_none` holding
  `left_control` (and `left_shift`) keeps the held Control as it is.
- fn. Released before its arrow, fn reaches macOS as a tap of the Globe key (keycode 179), even with the Globe key
  set to do nothing, and a screen reader stops speaking on it. Karabiner's `lazy` modifier leaked in some key
  orders. What works: in Wine, fn never leaves Karabiner. It sets a variable while held, and the rules do what fn
  would: fn + arrows are Home, End, Page Up and Page Down, fn + delete is forward delete, and fn + the top row is
  brightness, Mission Control, Spotlight, dictation, Do Not Disturb, media and volume, as on a MacBook.
- Repeat. A held key is sent again at the keyboard's repeat rate until its "up" arrives. Each repeat is a plain key
  down: Wine drops posted key downs marked as autorepeat.
- Shift passes through (Control + Shift + any of them).
- Permission. Posting keys to another app needs Accessibility. A launch agent gets no prompt from macOS, so open the
  app once normally to ask (`--request-access` below), and if a request was lost, `tccutil reset Accessibility
  <bundle id>` and ask again; otherwise add the app with the add button in Privacy and Security, Accessibility.
  Sign it with the player's Developer ID if they have one, so the permission survives rebuilds.

Also useful to know: in CrossOver's Wine, Command is Alt and Option stays a Mac Option key (it types characters);
`LeftOptionIsAlt` and `RightOptionIsAlt` under `HKCU\Software\Wine\Mac Driver` change that, per prefix.

## Building it

1. A folder that will stay put, say `~/wine-keys`, with `src/main.swift` (below) and `src/Info.plist`: an
   `LSUIElement` app with executable `WineKeys` and a bundle ID such as `com.<user>.winekeys`.
2. `swiftc -O -o WineKeys.app/Contents/MacOS/WineKeys src/main.swift`, copy the Info.plist in, and
   `codesign --force --sign "<Developer ID Application: ...>" WineKeys.app` (or `-` for ad hoc).
3. `open WineKeys.app --args --request-access`, and turn WineKeys on in Privacy and Security, Accessibility.
4. A launch agent in `~/Library/LaunchAgents/<bundle id>.plist` running `WineKeys.app/Contents/MacOS/WineKeys` with
   `RunAtLoad`, `KeepAlive` and `ProcessType` `Interactive`; `launchctl bootstrap gui/$(id -u) <plist>`.
5. Run the generator below, replace `__SOCKET__` with
   `~/Library/Application Support/wine-keys/command.sock` written out in full, put the file in
   `~/.config/karabiner/assets/complex_modifications/`, and have the player enable both rules under Complex
   Modifications, Add predefined rule, "Wine keys". Karabiner 16.3 or later, for `send_user_command`.
6. Check it: create `state/debug` next to the app, press the keys in the game, and read `state/wine-keys.log`
   (each press, the process it went to, and the front app). Delete `state/debug` afterwards.

### The rules (Python; writes rules.json)

```python
# Writes rules.json, the Karabiner-Elements rules for WineKeys. __SOCKET__ stands for the socket path.
import json

wine = {"type": "frontmost_application_if",
        "bundle_identifiers": ["^com\\.notproton\\.launcher\\.", "^local\\.sommelier\\.launcher\\."],
        "file_paths": ["/lib/wine/[^/]+/wine$", "/wine\\.app/Contents/MacOS/wine$", "/winetemp-[^/]+/[^/]+$"]}
fn_on = {"type": "variable_if", "name": "wine_keys_fn", "value": 1}
fn_off = {"type": "variable_unless", "name": "wine_keys_fn", "value": 1}
codes = {"left_arrow": 123, "right_arrow": 124, "down_arrow": 125, "up_arrow": 126,
         "home": 115, "end": 119, "page_up": 116, "page_down": 121}
fn_arrows = {"left_arrow": "home", "right_arrow": "end", "up_arrow": "page_up", "down_arrow": "page_down"}
top_row = {"f1": {"consumer_key_code": "display_brightness_decrement"},
           "f2": {"consumer_key_code": "display_brightness_increment"},
           "f3": {"apple_vendor_keyboard_key_code": "mission_control"},
           "f4": {"apple_vendor_keyboard_key_code": "spotlight"},
           "f5": {"consumer_key_code": "dictation"}, "f6": {"generic_desktop": "do_not_disturb"},
           "f7": {"consumer_key_code": "rewind"}, "f8": {"consumer_key_code": "play_or_pause"},
           "f9": {"consumer_key_code": "fast_forward"}, "f10": {"consumer_key_code": "mute"},
           "f11": {"consumer_key_code": "volume_decrement"}, "f12": {"consumer_key_code": "volume_increment"}}

def command(key, mods, phase):
    return {"send_user_command": {"endpoint": "__SOCKET__", "payload": {"key": key, "mods": mods, "phase": phase}}}

def to_winekeys(frm, to, held):
    # Control (and with Shift) + frm goes to WineKeys as to. vk_none holding the modifiers keeps Karabiner from
    # lifting and pressing again the Control the player holds.
    out = []
    for shift in (False, True):
        mods = "ctrl+shift" if shift else "ctrl"
        keep = ["left_control"] + (["left_shift"] if shift else [])
        out.append({"type": "basic",
                    "from": {"key_code": frm, "modifiers": {"mandatory": ["control"] + (["shift"] if shift else []),
                                                             "optional": ["caps_lock"]}},
                    "to": [{"key_code": "vk_none", "modifiers": keep}, command(codes[to], mods, "down")],
                    "to_after_key_up": [command(codes[to], mods, "up")],
                    "conditions": [wine, held]})
    return out

fn = {"type": "basic", "from": {"key_code": "fn", "modifiers": {"optional": ["any"]}},
      "to": [{"set_variable": {"name": "wine_keys_fn", "value": 1}}],
      "to_after_key_up": [{"set_variable": {"name": "wine_keys_fn", "value": 0}}], "conditions": [wine]}
fn_rules = [fn] + sum([to_winekeys(a, b, fn_on) for a, b in fn_arrows.items()], [])
fn_rules += [{"type": "basic", "from": {"key_code": a, "modifiers": {"optional": ["any"]}}, "to": [{"key_code": b}],
              "conditions": [wine, fn_on]} for a, b in fn_arrows.items()]
fn_rules.append({"type": "basic", "from": {"key_code": "delete_or_backspace", "modifiers": {"optional": ["any"]}},
                 "to": [{"key_code": "delete_forward"}], "conditions": [wine, fn_on]})
fn_rules += [{"type": "basic", "from": {"key_code": k, "modifiers": {"optional": ["any"]}}, "to": [v],
              "conditions": [wine, fn_on]} for k, v in top_row.items()]
ctrl_rules = sum([to_winekeys(a, a, fn_off) for a in ["left_arrow", "right_arrow", "up_arrow", "down_arrow"]], [])

rules = {"title": "Wine keys", "rules": [
    {"description": "Wine: fn + control + arrows reach Windows games as Control + Home, End, Page Up and Page Down, "
                    "not macOS window tiling; fn stays with Karabiner", "manipulators": fn_rules},
    {"description": "Wine: control + arrows reach Windows games, not Mission Control or Spaces", "manipulators": ctrl_rules}]}
open("rules.json", "w").write(json.dumps(rules, indent=2) + "\n")
```

### WineKeys (src/main.swift)

```swift
// WineKeys: the background half of the Wine keys rules in Karabiner-Elements.
//
// macOS takes Control + arrows for Mission Control and Spaces, and fn + Control + arrows (Control + Home, End,
// Page Up and Page Down) for window tiling, before the app in front sees them. Mac apps that want those keys
// claim them first; Wine does not, so Windows games never get them. While a Wine program is in front, Karabiner
// swallows the press and sends it here instead, as a send_user_command datagram with a payload of
// {"key": CODE, "mods": "ctrl" or "ctrl+shift", "phase": "down" or "up"}: a Mac virtual key code, the modifiers
// to send it with, and whether the key went down or came up. The key is posted straight to the front process
// (CGEvent postToPid), which skips the window server's shortcut handling, so Wine gets it as any other key.
//
// A held key repeats at the keyboard's own repeat rate, as macOS would repeat it, until its "up" arrives. Each
// repeat is another key down: Wine drops posted ones marked as repeats. After
// the key comes up, the modifiers actually held are sent too, so Wine's idea of Control and Shift matches the
// keyboard again.
//
// It stays running so each press costs about a millisecond. When state/debug exists next to the app, each press
// appends one line to state/wine-keys.log.
import AppKit

let socketPath = FileManager.default.homeDirectoryForCurrentUser.path
  + "/Library/Application Support/wine-keys/command.sock"
let stateDir = Bundle.main.bundleURL.deletingLastPathComponent().appendingPathComponent("state")

func say(_ line: String) {
  let text = "\(ISO8601DateFormatter().string(from: Date())) \(line)\n"
  let path = stateDir.appendingPathComponent("wine-keys.log").path
  if let h = FileHandle(forWritingAtPath: path) {
    h.seekToEndOfFile(); h.write(text.data(using: .utf8)!); h.closeFile()
  } else {
    try? FileManager.default.createDirectory(at: stateDir, withIntermediateDirectories: true)
    FileManager.default.createFile(atPath: path, contents: text.data(using: .utf8))
  }
}
func debug(_ line: @autoclosure () -> String) {
  if FileManager.default.fileExists(atPath: stateDir.appendingPathComponent("debug").path) { say(line()) }
}

// MARK: Keys

func flags(_ mods: String) -> CGEventFlags {
  var f: CGEventFlags = []
  for m in mods.split(separator: "+") {
    switch m {
    case "ctrl": f.insert(.maskControl)
    case "shift": f.insert(.maskShift)
    case "opt": f.insert(.maskAlternate)
    case "cmd": f.insert(.maskCommand)
    default: break
    }
  }
  return f
}

func post(_ code: CGKeyCode, down: Bool, flags: CGEventFlags, to pid: pid_t) {
  guard let e = CGEvent(keyboardEventSource: nil, virtualKey: code, keyDown: down) else { return }
  e.flags = flags
  e.postToPid(pid)
}

// Tells the process which modifiers are really held now.
func syncModifiers(_ pid: pid_t) {
  guard let e = CGEvent(source: nil) else { return }
  e.type = .flagsChanged
  e.flags = CGEventSource.flagsState(.hidSystemState)
  e.postToPid(pid)
}

// The keyboard's repeat settings, in seconds (System Settings, Keyboard), as macOS stores them: 15 ms units.
func repeatTimes() -> (first: Double, then: Double) {
  let g = UserDefaults.standard
  let first = g.object(forKey: "InitialKeyRepeat") as? Double ?? 25
  let then = g.object(forKey: "KeyRepeat") as? Double ?? 6
  return (max(first, 1) * 0.015, max(then, 1) * 0.015)
}

struct Held {
  let code: CGKeyCode
  let flags: CGEventFlags
  let pid: pid_t
  let timer: DispatchSourceTimer
}
var held: [CGKeyCode: Held] = [:]

// The Wine process to send keys to: the front application when it is Wine, else (NotProton puts a launcher app of
// its own in front of the game) the Wine process owning the topmost ordinary window. Steam's overlay puts a window
// of Steam Helper over the game, so the topmost window's owner alone is not enough.
// CrossOver's wine command links Wine's loader into a winetemp folder under the game's own name (kdtt.exe), so a
// game it starts shows up under that name rather than as "wine".
func isWine(_ pid: pid_t) -> Bool {
  NSRunningApplication(processIdentifier: pid)?.executableURL?.path.range(of: "/lib/wine/[^/]+/wine$|/winetemp-[^/]+/[^/]+$",
    options: .regularExpression) != nil
}

func wineTarget() -> pid_t? {
  if let front = NSWorkspace.shared.frontmostApplication?.processIdentifier, isWine(front) { return front }
  guard let windows = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID)
    as? [[String: Any]] else { return nil }
  return windows.lazy.filter { ($0[kCGWindowLayer as String] as? Int) == 0 }
    .compactMap { $0[kCGWindowOwnerPID as String] as? pid_t }.first(where: isWine)
}

func down(_ code: CGKeyCode, _ f: CGEventFlags) {
  guard let pid = wineTarget() else {
    debug("down \(code): no Wine program in front")
    return
  }
  let app = NSRunningApplication(processIdentifier: pid)
  if let old = held.removeValue(forKey: code) { old.timer.cancel() }
  post(code, down: true, flags: f, to: pid)
  let (first, then) = repeatTimes()
  let timer = DispatchSource.makeTimerSource(queue: .main)
  timer.schedule(deadline: .now() + first, repeating: then)
  timer.setEventHandler {
    post(code, down: true, flags: f, to: pid)
    debug("repeat \(code)")
  }
  timer.resume()
  held[code] = Held(code: code, flags: f, pid: pid, timer: timer)
  debug("down \(code) to \(app?.localizedName ?? "?") (\(pid)), front app \(NSWorkspace.shared.frontmostApplication?.localizedName ?? "?")")
}

func up(_ code: CGKeyCode) {
  guard let h = held.removeValue(forKey: code) else { return }
  h.timer.cancel()
  post(code, down: false, flags: h.flags, to: h.pid)
  syncModifiers(h.pid)
  debug("up \(code)")
}

// MARK: Commands

func handle(_ data: Data) {
  var object = try? JSONSerialization.jsonObject(with: data, options: [.fragmentsAllowed])
  if let text = object as? String, let inner = text.data(using: .utf8) {
    object = try? JSONSerialization.jsonObject(with: inner)
  }
  guard let command = object as? [String: Any], let key = command["key"] as? Int, let phase = command["phase"] as? String
  else {
    say("ignored a command it could not read: \(String(decoding: data, as: UTF8.self))")
    return
  }
  let code = CGKeyCode(key)
  let f = flags(command["mods"] as? String ?? "")
  DispatchQueue.main.async { phase == "up" ? up(code) : down(code, f) }
}

func listen() -> Int32? {
  let dir = (socketPath as NSString).deletingLastPathComponent
  try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
  unlink(socketPath)
  let fd = socket(AF_UNIX, SOCK_DGRAM, 0)
  guard fd >= 0 else { return nil }
  var addr = sockaddr_un()
  addr.sun_family = sa_family_t(AF_UNIX)
  let bytes = Array(socketPath.utf8)
  guard bytes.count < MemoryLayout.size(ofValue: addr.sun_path) else {
    say("the socket path is too long: \(socketPath)")
    return nil
  }
  withUnsafeMutableBytes(of: &addr.sun_path) { buf in
    for (i, b) in bytes.enumerated() { buf[i] = b }
  }
  let bound = withUnsafePointer(to: &addr) {
    $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
      bind(fd, $0, socklen_t(MemoryLayout<sockaddr_un>.size))
    }
  }
  guard bound == 0 else {
    say("could not open \(socketPath): \(String(cString: strerror(errno)))")
    close(fd)
    return nil
  }
  return fd
}

// MARK: Start

// Posting keys to another app needs Accessibility permission; asking for it lists WineKeys there and, the first
// time, shows macOS's prompt. macOS shows no prompt to a launch agent, so setup.sh first opens the app with
// --request-access, which only asks and then quits.
if CommandLine.arguments.contains("--request-access") {
  if !CGPreflightPostEventAccess() {
    _ = CGRequestPostEventAccess()
    _ = AXIsProcessTrustedWithOptions([kAXTrustedCheckOptionPrompt.takeUnretainedValue(): true] as CFDictionary)
  }
  DispatchQueue.main.asyncAfter(deadline: .now() + 30) { exit(0) }
  RunLoop.main.run()
}
if !CGPreflightPostEventAccess() {
  _ = CGRequestPostEventAccess()
  _ = AXIsProcessTrustedWithOptions([kAXTrustedCheckOptionPrompt.takeUnretainedValue(): true] as CFDictionary)
  say("waiting for Accessibility permission; keys it sends are dropped until it is on")
}
guard let fd = listen() else { exit(1) }
say("started, listening on \(socketPath)")

Thread {
  var buffer = [UInt8](repeating: 0, count: 65536)
  while true {
    let n = recv(fd, &buffer, buffer.count, 0)
    if n > 0 {
      handle(Data(buffer[0..<n]))
    } else if n < 0 && errno != EINTR {
      say("reading commands failed: \(String(cString: strerror(errno)))")
      exit(1)
    }
  }
}.start()

RunLoop.main.run()
```

## Diagnosis

- What the game receives: a tiny Windows program, built with mingw-w64, whose window procedure writes each
  `WM_KEYDOWN`, `WM_KEYUP`, `WM_SYSKEYDOWN` and `WM_SYSKEYUP` with `GetKeyState(VK_CONTROL)` and friends to a file,
  run in a throwaway bottle. Plain Control arriving with no key after it means macOS or Karabiner kept the key.
- What macOS passes on: a listen-only `CGEvent.tapCreate` at `.cgSessionEventTap` that logs key and flags-changed
  events with `NSWorkspace.shared.frontmostApplication`. Log only modifiers, arrows, Home, End, Page Up and Down and
  keycode 179, never letters: it would otherwise record everything the player types. Keys a rule swallowed do not
  appear; keys that slipped past it do, with the app that was in front.
- Never send test keystrokes with System Events unless the Wine window is confirmed to be in front: macOS may
  refuse to bring a Wine window forward, and the keys then go to whatever app the player is using.
