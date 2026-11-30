// The one window: a page at a time (the games list, a game, the voices), with a status line under it. Pages are
// swapped in place, as Loadstone does, so keyboard focus always lands on something on the page that is showing.
import AppKit

class PageView: NSView {
    unowned let main: MainWindow

    init(main: MainWindow) {
        self.main = main
        super.init(frame: .zero)
    }

    required init?(coder: NSCoder) { fatalError() }

    /// Where keyboard focus goes when the page appears.
    var initialFocus: NSView? { nil }
    /// Controls to grey out while an operation runs (the focused one stays enabled; see MainWindow.beginBusy).
    var controls: [NSControl] { [] }
    /// Called after the page is shown.
    func appeared() {}
}

final class MainWindow: NSWindowController, NSWindowDelegate {
    private let container = NSView()
    private let status = NSTextField(labelWithString: "")
    private(set) var page: PageView?
    private var disabled: [NSControl] = []
    private(set) var busy = false

    init() {
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 760, height: 580),
                              styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        window.title = "Sommelier"
        window.minSize = NSSize(width: 560, height: 420)
        window.setFrameAutosaveName("Sommelier")
        super.init(window: window)
        window.delegate = self

        status.setAccessibilityLabel("Status")
        status.lineBreakMode = .byTruncatingTail
        let content = NSView()
        content.translatesAutoresizingMaskIntoConstraints = false
        container.translatesAutoresizingMaskIntoConstraints = false
        status.translatesAutoresizingMaskIntoConstraints = false
        let rule = NSBox()
        rule.boxType = .separator
        rule.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(container)
        content.addSubview(rule)
        content.addSubview(status)
        NSLayoutConstraint.activate([
            container.topAnchor.constraint(equalTo: content.topAnchor),
            container.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            container.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            rule.topAnchor.constraint(equalTo: container.bottomAnchor),
            rule.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            rule.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            status.topAnchor.constraint(equalTo: rule.bottomAnchor, constant: 6),
            status.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            status.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            status.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -8),
        ])
        window.contentView = content
        window.center()
    }

    required init?(coder: NSCoder) { fatalError() }

    // MARK: Pages

    func show(_ newPage: PageView) {
        page?.removeFromSuperview()
        page = newPage
        newPage.translatesAutoresizingMaskIntoConstraints = false
        container.addSubview(newPage)
        NSLayoutConstraint.activate([
            newPage.topAnchor.constraint(equalTo: container.topAnchor),
            newPage.bottomAnchor.constraint(equalTo: container.bottomAnchor),
            newPage.leadingAnchor.constraint(equalTo: container.leadingAnchor),
            newPage.trailingAnchor.constraint(equalTo: container.trailingAnchor),
        ])
        window?.layoutIfNeeded()
        if let f = newPage.initialFocus { window?.makeFirstResponder(f) }
        newPage.appeared()
    }

    func showGames(selecting id: String? = nil) {
        let p = GamesPage(main: self)
        show(p)
        p.load(selecting: id)
    }

    func showGame(_ game: Game) {
        show(GamePage(main: self, game: game))
    }

    func showInstall(_ file: URL) {
        show(InstallPage(main: self, file: file))
    }

    func showUninstall() {
        show(UninstallPage(main: self))
    }

    func showVoices() {
        let p = VoicesPage(main: self)
        show(p)
        p.load()
    }

    // MARK: Status and operations

    func setStatus(_ text: String, announce: Bool = false) {
        status.stringValue = text
        if announce { UI.announce(text) }
    }

    /// Greys out the page while something runs, except the control holding keyboard focus: disabling that one
    /// throws focus somewhere else, and a screen reader then reads a tour of the page while the player waits. Every
    /// action checks `busy` first, so the still-enabled control cannot start a second operation.
    func beginBusy() {
        busy = true
        let focused = window?.firstResponder
        disabled = (page?.controls ?? []).filter { c in
            c.isEnabled && c !== focused && !((focused as? NSView)?.isDescendant(of: c) ?? false)
        }
        disabled.forEach { $0.isEnabled = false }
    }

    func endBusy() {
        busy = false
        disabled.forEach { $0.isEnabled = true }
        disabled = []
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        guard busy else { return true }
        return UI.alert("Sommelier is still working", "Closing now could leave the game partly set up. Close anyway?",
                        buttons: ["Close", "Cancel"], style: .warning, in: window) == 0
    }

    func windowWillClose(_ notification: Notification) {
        NSApp.terminate(nil)
    }
}

/// Steam, for writing a game's launch options: Steam rewrites its settings when it quits, so the helper may only
/// write them while Steam is closed.
enum Steam {
    static let bundleID = "com.valvesoftware.steam"

    static var isRunning: Bool {
        !NSRunningApplication.runningApplications(withBundleIdentifier: bundleID).isEmpty
    }

    /// Asks Steam to quit and waits up to a minute for it to go. done(true) once it has.
    static func quit(done: @escaping (Bool) -> Void) {
        NSRunningApplication.runningApplications(withBundleIdentifier: bundleID).forEach { $0.terminate() }
        var waited = 0.0
        func check() {
            if !isRunning {
                // Steam writes its settings as it exits; give it a moment after the process is gone.
                DispatchQueue.main.asyncAfter(deadline: .now() + 1) { done(true) }
            } else if waited >= 60 {
                done(false)
            } else {
                waited += 0.5
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.5, execute: check)
            }
        }
        check()
    }

    static func open() {
        guard let url = NSWorkspace.shared.urlForApplication(withBundleIdentifier: bundleID) else { return }
        let config = NSWorkspace.OpenConfiguration()
        config.activates = false
        NSWorkspace.shared.openApplication(at: url, configuration: config)
    }
}
