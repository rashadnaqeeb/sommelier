// One game: its state, its folder, an activity log, and Set Up, Remove and Play. Setting up runs `sommelier setup`
// and narrates its output into the log. A Steam game's launch options can only be written while Steam is closed,
// so the page offers to quit Steam first (and opens it again afterwards) rather than send the player to Steam's
// Properties window.
import AppKit

final class GamePage: PageView {
    private var game: Game
    private var back: NSButton!
    private var primary: NSButton!
    private var remove: NSButton!
    private var play: NSButton!
    private var finder: NSButton!
    private var nvda: NSButton?
    private let state = UI.label("")
    private let log: NSTextView
    private let logScroll: NSScrollView

    init(main: MainWindow, game: Game) {
        self.game = game
        (logScroll, log) = UI.log(label: "Activity")
        super.init(main: main)

        back = UI.button("Back", self, #selector(goBack))
        back.keyEquivalent = "\u{1b}"
        let heading = UI.label(game.name, bold: true, size: 17)
        heading.setAccessibilityRole(.staticText)

        let folderLabel = UI.caption(game.isSteam ? "Folder:" : "Program:")
        let folder = NSTextField(string: game.isSteam ? game.folder : (game.exe ?? game.folder))
        folder.isEditable = false
        folder.isSelectable = true
        folder.setAccessibilityLabel(game.isSteam ? "Folder" : "Program")
        folder.lineBreakMode = .byTruncatingMiddle
        finder = UI.button("Show in Finder", self, #selector(showInFinder))
        let folderRow = UI.row([folderLabel, folder, finder])
        folder.setContentHuggingPriority(.defaultLow, for: .horizontal)

        var views: [NSView] = [back, heading, state, folderRow]
        if game.isSteam {
            let options = game.launchOptions ?? ""
            let optionsLabel = UI.caption("Launch options:")
            let optionsField = NSTextField(string: options.isEmpty ? "(none)" : options)
            optionsField.isEditable = false
            optionsField.isSelectable = true
            optionsField.lineBreakMode = .byTruncatingTail
            optionsField.setAccessibilityLabel("Launch options")
            optionsField.setContentHuggingPriority(.defaultLow, for: .horizontal)
            views.append(UI.row([optionsLabel, optionsField]))
        } else {
            let box = UI.checkbox("Add NVDA's controller client next to the game (for BGT and NVGT games that ship none)",
                                  self, #selector(noop))
            box.state = (game.addNvda ?? false) ? .on : .off
            nvda = box
            views.append(box)
        }

        views.append(UI.caption("Activity:"))
        views.append(logScroll)

        primary = UI.button(game.primaryTitle, self, #selector(setUp))
        remove = UI.button("Remove", self, #selector(removeGame))
        play = UI.button("Play", self, #selector(playGame))
        views.append(UI.row([primary, remove, play]))

        let stack = UI.column(views)
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.topAnchor.constraint(equalTo: topAnchor),
            stack.bottomAnchor.constraint(equalTo: bottomAnchor),
            stack.leadingAnchor.constraint(equalTo: leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor),
            logScroll.leadingAnchor.constraint(equalTo: stack.leadingAnchor, constant: 16),
            logScroll.trailingAnchor.constraint(equalTo: stack.trailingAnchor, constant: -16),
            folderRow.trailingAnchor.constraint(lessThanOrEqualTo: stack.trailingAnchor, constant: -16),
            state.trailingAnchor.constraint(lessThanOrEqualTo: stack.trailingAnchor, constant: -16),
        ])
        for v in views where v is NSStackView {
            v.trailingAnchor.constraint(lessThanOrEqualTo: stack.trailingAnchor, constant: -16).isActive = true
        }
        nvda?.trailingAnchor.constraint(lessThanOrEqualTo: stack.trailingAnchor, constant: -16).isActive = true
        logScroll.setContentHuggingPriority(.defaultLow, for: .vertical)
        refreshControls()
    }

    required init?(coder: NSCoder) { fatalError() }

    override var initialFocus: NSView? { primary.isEnabled ? primary : back }
    override var controls: [NSControl] { [back, primary, remove, play, finder] + (nvda.map { [$0] } ?? []) }

    override func appeared() {
        main.setStatus(game.name + ": " + game.stateWord + ".")
        UI.announce(game.name + ". " + game.stateSentence)
    }

    private func refreshControls() {
        state.stringValue = game.stateSentence
        primary.title = game.primaryTitle
        primary.isEnabled = game.canSetUp
        remove.isEnabled = game.canRemove
        play.isEnabled = game.canPlay
    }

    @objc private func noop() {}

    // MARK: Actions

    @objc private func goBack() {
        guard !main.busy else { return }
        main.showGames(selecting: game.id)
    }

    @objc private func showInFinder() {
        let path = game.isSteam ? game.folder : (game.exe ?? game.folder)
        NSWorkspace.shared.activateFileViewerSelecting([URL(fileURLWithPath: path)])
    }

    @objc private func playGame() {
        guard !main.busy, game.canPlay else { return }
        if game.isSteam {
            if let url = URL(string: "steam://rungameid/\(game.id)") { NSWorkspace.shared.open(url) }
            main.setStatus("Asked Steam to start \(game.name).", announce: true)
        } else if let launcher = game.launcher {
            NSWorkspace.shared.open(URL(fileURLWithPath: launcher))
            main.setStatus("Starting \(game.name).", announce: true)
        }
    }

    @objc private func setUp() {
        guard !main.busy, game.canSetUp else { return }
        var args = ["setup"]
        if game.isSteam {
            args.append(game.id)
        } else {
            if nvda?.state == .on { args.append("--add-nvda") }
            if let bottle = game.bottle { args += ["--bottle", bottle] }
            args.append(game.exe ?? game.id)
            if let extra = game.args, !extra.isEmpty { args += ["--"] + extra }
        }
        run(args, doing: "Setting up \(game.name)", done: "\(game.name) is set up.", failed: "Setup did not finish.")
    }

    @objc private func removeGame() {
        guard !main.busy, game.canRemove else { return }
        let what = game.isSteam
            ? "Sommelier's files come out of the game's folder and its Windows prefix, and sommelier-run comes out of its launch options."
            : "The launcher next to the game is deleted and Sommelier's files come out of the game's folder. The game itself stays."
        guard UI.alert("Remove Sommelier from \(game.name)?", what, buttons: ["Remove", "Cancel"], in: window) == 0 else { return }
        if !game.isSteam && game.state == "missing" {
            run(["games", "--forget", game.exe ?? game.id], doing: "Removing \(game.name) from the list",
                done: "\(game.name) is off the list.", failed: "It could not be taken off the list.", thenBack: true)
            return
        }
        run(["setup", "--remove", game.isSteam ? game.id : (game.exe ?? game.id)], doing: "Removing Sommelier from \(game.name)",
            done: "Sommelier is removed from \(game.name).", failed: "Removing did not finish.", thenBack: !game.isSteam)
    }

    // MARK: Running the helper

    /// Runs the helper with args, narrating into the log. For a Steam game's setup or removal while Steam is
    /// open, first asks to quit Steam, and opens it again after.
    private func run(_ args: [String], doing: String, done: String, failed: String, thenBack: Bool = false) {
        let touchesSteam = game.isSteam && args.first == "setup"
        guard touchesSteam && Steam.isRunning else {
            execute(args, doing: doing, done: done, failed: failed, thenBack: thenBack, reopenSteam: false)
            return
        }
        let choice = UI.alert("Steam is open",
                              "Sommelier can change \(game.name)'s launch options itself only while Steam is closed, because Steam rewrites its settings when it quits. Quit Steam now? Sommelier opens it again when it's done.\n\nOr copy the launch options instead, and paste them into the game's Properties in Steam yourself.",
                              buttons: ["Quit Steam and Continue", "Copy Launch Options Instead", "Cancel"], in: window)
        switch choice {
        case 0:
            main.beginBusy()
            log.append("Quitting Steam…")
            main.setStatus("Waiting for Steam to quit…", announce: true)
            Steam.quit { [weak self] quit in
                guard let self else { return }
                self.main.endBusy()
                if !quit {
                    self.log.append("Steam did not quit within a minute.")
                    self.main.setStatus("Steam did not quit.", announce: true)
                    UI.alert("Steam did not quit", "Quit Steam yourself, then try again.", style: .warning, in: self.window)
                    return
                }
                self.execute(args, doing: doing, done: done, failed: failed, thenBack: thenBack, reopenSteam: true)
            }
        case 1:
            execute(args, doing: doing, done: done, failed: failed, thenBack: thenBack, reopenSteam: false, copying: true)
        default:
            return
        }
    }

    private func execute(_ args: [String], doing: String, done: String, failed: String, thenBack: Bool, reopenSteam: Bool,
                         copying: Bool = false) {
        main.beginBusy()
        log.append(doing + "…")
        main.setStatus(doing + "…", announce: true)
        var lastLines: [String] = []
        Runner.run(Paths.helper, args, onLine: { [weak self] line in
            let text = line.hasPrefix("sommelier: ") ? String(line.dropFirst("sommelier: ".count)) : line
            self?.log.append(text)
            lastLines.append(text)
        }) { [weak self] status, _, err in
            guard let self else { return }
            self.main.endBusy()
            if reopenSteam {
                Steam.open()
                self.log.append("Opening Steam again.")
            }
            if status == 0 && copying, let instruction = lastLines.last(where: { $0.hasPrefix("Steam is running") }) {
                // Nothing was written to Steam: the player still has to change the launch options there.
                self.main.setStatus("Change the launch options in Steam to finish.", announce: true)
                UI.alert("Finish in Steam", instruction, in: self.window)
            } else if status == 0 {
                self.main.setStatus(done, announce: true)
            } else {
                self.main.setStatus(failed, announce: true)
                let reason = Messages.clean(err)
                UI.alert(failed, reason.isEmpty ? "The activity log says what happened." : reason, style: .warning, in: self.window)
            }
            if thenBack && status == 0 {
                self.main.showGames()
                return
            }
            self.reloadGame()
        }
    }

    /// Reads the game's state again after an operation, staying on this page.
    private func reloadGame() {
        Runner.json(["games", "--json"], as: GameList.self) { [weak self] result in
            guard let self, case .success(let list) = result else { return }
            if let fresh = list.games.first(where: { $0.id.caseInsensitiveCompare(self.game.id) == .orderedSame }) {
                self.game = fresh
                self.refreshControls()
            }
        }
    }
}
