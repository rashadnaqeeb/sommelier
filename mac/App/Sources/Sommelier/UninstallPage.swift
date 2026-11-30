// Uninstalling, from the Sommelier menu after a confirmation: runs `sommelier uninstall`, narrating into an
// activity log, quitting Steam first (and opening it again) when a Steam game's launch options need changing. When
// it worked, the app's own settings go and the app moves to the Trash; Quit is all that is left to do. When it did
// not, Back returns to the games and nothing more is deleted.
import AppKit

final class UninstallPage: PageView {
    private var back: NSButton!
    private var quit: NSButton!
    private let state = UI.label("Uninstalling Sommelier…")
    private let log: NSTextView
    private let logScroll: NSScrollView
    /// Set once the files are gone, so quitting also takes the app's settings (AppDelegate).
    static private(set) var finished = false

    override init(main: MainWindow) {
        (logScroll, log) = UI.log(label: "Activity")
        super.init(main: main)
        let heading = UI.label("Uninstall Sommelier", bold: true, size: 17)
        heading.setAccessibilityRole(.staticText)
        back = UI.button("Back", self, #selector(goBack))
        back.keyEquivalent = "\u{1b}"
        back.isEnabled = false
        quit = UI.button("Quit", self, #selector(quitApp))
        quit.isEnabled = false
        let stack = UI.column([heading, state, UI.caption("Activity:"), logScroll, UI.row([back, quit])])
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.topAnchor.constraint(equalTo: topAnchor),
            stack.bottomAnchor.constraint(equalTo: bottomAnchor),
            stack.leadingAnchor.constraint(equalTo: leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor),
            logScroll.leadingAnchor.constraint(equalTo: stack.leadingAnchor, constant: 16),
            logScroll.trailingAnchor.constraint(equalTo: stack.trailingAnchor, constant: -16),
            state.trailingAnchor.constraint(lessThanOrEqualTo: stack.trailingAnchor, constant: -16),
        ])
        logScroll.setContentHuggingPriority(.defaultLow, for: .vertical)
    }

    required init?(coder: NSCoder) { fatalError() }

    // The log holds focus while it runs, so the screen reader stays put; the button that is left takes it after.
    override var initialFocus: NSView? { log }
    override var controls: [NSControl] { [] }

    override func appeared() {
        main.setStatus("Uninstalling Sommelier…", announce: true)
        main.beginBusy()
        // Steam has to be closed only when a game's launch options name sommelier-run, in any account, installed or not.
        Runner.json(["games", "--json"], as: GameList.self) { [weak self] result in
            guard let self else { return }
            self.main.endBusy()
            let needsSteam = (try? result.get())?.steamOptionsNameSommelier ?? false
            guard needsSteam && Steam.isRunning else {
                self.uninstall(reopenSteam: false)
                return
            }
            let choice = UI.alert("Steam is open",
                                  "Sommelier has to take itself out of your Steam games' launch options, which it can do only while Steam is closed, because Steam rewrites its settings when it quits. Quit Steam now? Sommelier opens it again when it's done.",
                                  buttons: ["Quit Steam and Continue", "Cancel"], in: self.window)
            guard choice == 0 else {
                self.stopped("Nothing was uninstalled.")
                return
            }
            self.main.beginBusy()
            self.log.append("Quitting Steam…")
            self.main.setStatus("Waiting for Steam to quit…", announce: true)
            Steam.quit { [weak self] didQuit in
                guard let self else { return }
                self.main.endBusy()
                guard didQuit else {
                    self.log.append("Steam did not quit within a minute.")
                    self.stopped("Steam did not quit. Quit it yourself, then uninstall again.")
                    return
                }
                self.uninstall(reopenSteam: true)
            }
        }
    }

    private func uninstall(reopenSteam: Bool) {
        main.beginBusy()
        Runner.run(Paths.helper, ["uninstall", "--yes"], onLine: { [weak self] line in
            self?.log.append(line.hasPrefix("sommelier: ") ? String(line.dropFirst("sommelier: ".count)) : line)
        }) { [weak self] status, _, err in
            guard let self else { return }
            self.main.endBusy()
            if reopenSteam {
                Steam.open()
                self.log.append("Opening Steam again.")
            }
            guard status == 0 else {
                let reason = Messages.clean(err)
                self.stopped("Uninstalling did not finish.")
                UI.alert("Uninstalling did not finish",
                         reason.isEmpty ? "The activity log says what happened." : reason, style: .warning, in: self.window)
                return
            }
            UninstallPage.finished = true
            // So AppKit does not write the window's place and state again as the app quits (AppDelegate removes them).
            self.window?.setFrameAutosaveName("")
            self.window?.isRestorable = false
            // A copy run outside a built app (swift run) is not moved.
            if Paths.payload != nil {
                let bundle = Bundle.main.bundleURL
                do {
                    try FileManager.default.trashItem(at: bundle, resultingItemURL: nil)
                    self.log.append("Moved \(bundle.lastPathComponent) to the Trash.")
                } catch {
                    self.log.append("\(bundle.lastPathComponent) could not be moved to the Trash (\(error.localizedDescription)); delete it yourself.")
                }
            }
            self.state.stringValue = "Sommelier is uninstalled. Choose Quit to close it."
            self.quit.isEnabled = true
            self.window?.makeFirstResponder(self.quit)
            self.main.setStatus("Sommelier is uninstalled.", announce: true)
        }
    }

    /// Nothing more will happen: say why, and let Back return to the games.
    private func stopped(_ text: String) {
        state.stringValue = text + " Choose Back to return to the games."
        back.isEnabled = true
        window?.makeFirstResponder(back)
        main.setStatus(text, announce: true)
    }

    @objc private func goBack() {
        guard !main.busy, back.isEnabled else { return }
        main.showGames()
    }

    @objc private func quitApp() {
        NSApp.terminate(nil)
    }
}
