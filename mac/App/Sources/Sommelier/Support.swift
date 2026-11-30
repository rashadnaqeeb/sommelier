// Paths, running the helper, the helper's JSON, and small builders for the controls every page uses.
import AppKit

enum Paths {
    /// HOME when it is set, as the helper reads it, so a test can give both a home of their own.
    static let home = ProcessInfo.processInfo.environment["HOME"].flatMap { $0.hasPrefix("/") ? URL(fileURLWithPath: $0, isDirectory: true) : nil }
        ?? FileManager.default.homeDirectoryForCurrentUser
    static let support = home.appendingPathComponent("Library/Application Support/Sommelier")
    static let helper = support.appendingPathComponent("helper/Sommelier")
    static let log = home.appendingPathComponent("Library/Logs/Sommelier.log")
    static let linkScript = support.appendingPathComponent("link-command.sh")
    /// The payload inside the app (see mac/build-payload.sh); nil when run outside a built app.
    static var payload: URL? {
        guard let url = Bundle.main.resourceURL?.appendingPathComponent("payload"),
              FileManager.default.fileExists(atPath: url.appendingPathComponent("version").path) else { return nil }
        return url
    }
}

/// Runs a program to the end, off the main thread. Each line of its output, standard output and standard error
/// alike, goes to onLine on the main thread as it arrives; done gets the exit status and the standard error text.
enum Runner {
    static func run(_ program: URL, _ args: [String], onLine: ((String) -> Void)? = nil,
                    done: @escaping (Int32, String, String) -> Void) {
        let process = Process()
        process.executableURL = program
        process.arguments = args
        let out = Pipe(), err = Pipe()
        process.standardOutput = out
        process.standardError = err
        process.standardInput = FileHandle.nullDevice
        do {
            try process.run()
        } catch {
            DispatchQueue.main.async { done(-1, "", error.localizedDescription) }
            return
        }
        // Each pipe is read to its end on a thread of its own, passing on whole lines as they come; the process is
        // waited for only once both have ended, so nothing it wrote is lost.
        func drain(_ pipe: Pipe) -> String {
            var all = Data(), partial = Data()
            let handle = pipe.fileHandleForReading
            while true {
                let chunk = handle.availableData
                if chunk.isEmpty { break }
                all.append(chunk)
                partial.append(chunk)
                var lines: [String] = []
                while let nl = partial.firstIndex(of: 0x0A) {
                    lines.append(String(decoding: partial[partial.startIndex..<nl], as: UTF8.self))
                    partial = Data(partial[partial.index(after: nl)...])
                }
                if let onLine, !lines.isEmpty { DispatchQueue.main.async { lines.forEach(onLine) } }
            }
            if let onLine, !partial.isEmpty {
                let last = String(decoding: partial, as: UTF8.self)
                DispatchQueue.main.async { onLine(last) }
            }
            return String(decoding: all, as: UTF8.self)
        }
        let group = DispatchGroup()
        var outText = "", errText = ""
        DispatchQueue.global().async(group: group) { outText = drain(out) }
        DispatchQueue.global().async(group: group) { errText = drain(err) }
        group.notify(queue: .global()) {
            process.waitUntilExit()
            let status = process.terminationStatus
            DispatchQueue.main.async { done(status, outText, errText) }
        }
    }

    /// The helper, with its JSON answer decoded.
    static func json<T: Decodable>(_ args: [String], as type: T.Type, done: @escaping (Result<T, AppError>) -> Void) {
        run(Paths.helper, args) { status, out, err in
            guard status == 0 else {
                done(.failure(AppError(Messages.clean(err).isEmpty ? "The sommelier command failed (\(status))." : Messages.clean(err))))
                return
            }
            do {
                done(.success(try JSONDecoder().decode(T.self, from: Data(out.utf8))))
            } catch {
                done(.failure(AppError("The sommelier command gave an answer the app could not read: \(error.localizedDescription)")))
            }
        }
    }
}

struct AppError: Error {
    var message: String
    init(_ message: String) { self.message = message }
}

enum Messages {
    /// The helper's error text without its "sommelier: " prefixes.
    static func clean(_ text: String) -> String {
        text.split(separator: "\n").map { line in
            line.hasPrefix("sommelier: ") ? String(line.dropFirst("sommelier: ".count)) : String(line)
        }.joined(separator: "\n").trimmingCharacters(in: .whitespacesAndNewlines)
    }
}

// MARK: - The helper's JSON

struct GameList: Decodable {
    var steamFound: Bool
    var steamRunning: Bool
    var steamProblem: String?
    var steamOptionsNameSommelier: Bool?
    var games: [Game]
}

struct Game: Decodable {
    var kind: String            // "steam" or "exe"
    var id: String              // the app id, or the exe's path
    var name: String
    var folder: String
    var state: String
    var launchOptions: String?
    var exe: String?
    var args: [String]?
    var addNvda: Bool?
    var bottle: String?
    var launcher: String?
    var removable: Bool?

    var isSteam: Bool { kind == "steam" }

    /// A game just picked with Add a Non-Steam Game, not set up yet.
    static func new(exe: URL) -> Game {
        Game(kind: "exe", id: exe.path, name: exe.deletingPathExtension().lastPathComponent.replacingOccurrences(of: "_", with: " "),
             folder: exe.deletingLastPathComponent().path, state: "not-set-up", launchOptions: nil, exe: exe.path,
             args: [], addNvda: false, bottle: nil, launcher: nil, removable: false)
    }

    /// Short state for the games list.
    var stateWord: String {
        switch state {
        case "set-up": return "set up"
        case "outdated": return "needs updating"
        case "partly": return "partly set up"
        case "needs-first-launch": return "launch it once with NotProton first"
        case "missing": return "its program is missing"
        default: return "not set up"
        }
    }

    /// A sentence for the game's page.
    var stateSentence: String {
        switch state {
        case "set-up":
            return isSteam ? "Set up. Play it from Steam, or with Play here." : "Set up. Open it with Play here, or its launcher next to the game."
        case "outdated":
            return "Set up with an older Sommelier, or a CrossOver update undid part of it. Choose Update."
        case "partly":
            return "Partly set up: an earlier setup did not finish, or something undid part of it. Choose Finish Setup."
        case "needs-first-launch":
            return "Steam has not run this game with NotProton yet, so it has no Windows folder to set up. In Steam, set it to NotProton (Properties, Compatibility), launch it once and quit it. Then choose Refresh."
                + (removable == true ? " Remove takes out what an earlier setup left." : "")
        case "missing":
            return "The game's program is no longer at \(exe ?? folder). It was moved or deleted. Remove takes it off the list."
        default:
            return "Not set up. Choose Set Up to give it speech."
        }
    }

    var canSetUp: Bool { state != "needs-first-launch" && state != "missing" }
    var canRemove: Bool { removable ?? false }
    var canPlay: Bool { state == "set-up" || state == "outdated" }

    var primaryTitle: String {
        switch state {
        case "set-up": return "Set Up Again"
        case "outdated": return "Update"
        case "partly": return "Finish Setup"
        default: return "Set Up"
        }
    }
}

struct VoiceList: Decodable {
    var file: String
    var systemVoice: String?
    var systemLanguage: String
    var voices: [WindowsVoice]
    var installed: [MacVoice]
}

struct WindowsVoice: Decodable {
    var name: String
    var setVoice: String?
    var setVoiceInstalled: Bool
    var setRate: Double?
    var voiceId: String?
    var voiceName: String
    var rate: Double
    var rateFrom: String

    var isDefault: Bool { name == "Sommelier" }
}

struct MacVoice: Decodable {
    var id: String
    var name: String
    var language: String?
    var primaryLanguage: String
    var listed: String
}

// MARK: - Controls

enum UI {
    static func label(_ text: String, bold: Bool = false, size: CGFloat? = nil) -> NSTextField {
        let l = NSTextField(wrappingLabelWithString: text)
        if bold || size != nil {
            let s = size ?? NSFont.systemFontSize
            l.font = bold ? .boldSystemFont(ofSize: s) : .systemFont(ofSize: s)
        }
        l.isSelectable = true
        return l
    }

    static func button(_ title: String, _ target: AnyObject, _ action: Selector) -> NSButton {
        let b = NSButton(title: title, target: target, action: action)
        b.bezelStyle = .rounded
        return b
    }

    /// A label beside a control that carries the same name, kept out of the accessibility tree so a screen reader
    /// does not read it twice.
    static func caption(_ text: String) -> NSTextField {
        let l = NSTextField(labelWithString: text)
        l.setAccessibilityElement(false)
        l.cell?.setAccessibilityElement(false)
        return l
    }

    static func checkbox(_ title: String, _ target: AnyObject, _ action: Selector) -> NSButton {
        NSButton(checkboxWithTitle: title, target: target, action: action)
    }

    static func row(_ views: [NSView]) -> NSStackView {
        let s = NSStackView(views: views)
        s.orientation = .horizontal
        s.alignment = .centerY
        s.spacing = 8
        return s
    }

    static func column(_ views: [NSView]) -> NSStackView {
        let s = NSStackView(views: views)
        s.orientation = .vertical
        s.alignment = .leading
        s.spacing = 10
        s.edgeInsets = NSEdgeInsets(top: 16, left: 16, bottom: 16, right: 16)
        return s
    }

    /// A read-only text area that keeps what it is given, for activity logs.
    static func log(label: String) -> (NSScrollView, NSTextView) {
        let scroll = NSTextView.scrollableTextView()
        let text = scroll.documentView as! NSTextView
        text.isEditable = false
        text.isSelectable = true
        text.font = .systemFont(ofSize: NSFont.systemFontSize)
        text.setAccessibilityLabel(label)
        scroll.heightAnchor.constraint(greaterThanOrEqualToConstant: 120).isActive = true
        return (scroll, text)
    }

    /// Says something through the screen reader without moving focus.
    static func announce(_ text: String) {
        guard let window = NSApp.mainWindow ?? NSApp.windows.first else { return }
        NSAccessibility.post(element: window, notification: .announcementRequested,
                             userInfo: [.announcement: text, .priority: NSAccessibilityPriorityLevel.high.rawValue])
    }

    /// An alert; the index of the button chosen. destructive: the first button does something that cannot be undone,
    /// so it is marked so and Return does not choose it (Escape still cancels).
    @discardableResult
    static func alert(_ title: String, _ text: String, buttons: [String] = ["OK"], style: NSAlert.Style = .informational,
                      destructive: Bool = false, in window: NSWindow?) -> Int {
        let a = NSAlert()
        a.messageText = title
        a.informativeText = text
        a.alertStyle = style
        for b in buttons { a.addButton(withTitle: b) }
        if destructive, let first = a.buttons.first {
            first.hasDestructiveAction = true
            first.keyEquivalent = ""
        }
        if buttons.contains(where: { $0 == "Cancel" }) {
            a.buttons.first(where: { $0.title == "Cancel" })?.keyEquivalent = "\u{1b}"
        }
        let response = a.runModal()
        return response.rawValue - NSApplication.ModalResponse.alertFirstButtonReturn.rawValue
    }
}

extension NSTextView {
    func append(_ line: String) {
        let atEnd = string.isEmpty ? line : "\n" + line
        textStorage?.append(NSAttributedString(string: atEnd, attributes: [
            .font: NSFont.systemFont(ofSize: NSFont.systemFontSize),
            .foregroundColor: NSColor.textColor,
        ]))
        scrollToEndOfDocument(nil)
    }
}
