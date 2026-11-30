// Installing a game from its installer or archive, from Install a Game from Windows Installer on the games page: runs `sommelier install`,
// narrating into an activity log. When it worked, the game's page takes over; when the helper could not tell which
// program is the game, a file chooser opens on the folder it installed into. When it failed, Back returns to the
// games.
import AppKit
import UniformTypeIdentifiers

final class InstallPage: PageView {
    private let file: URL
    private var back: NSButton!
    private let state = UI.label("")
    private let log: NSTextView
    private let logScroll: NSScrollView

    /// What the open panel offers: installers and archives.
    static let fileTypes: [UTType] = ["exe", "msi", "zip", "7z", "rar"].compactMap { UTType(filenameExtension: $0) }

    init(main: MainWindow, file: URL) {
        self.file = file
        (logScroll, log) = UI.log(label: "Activity")
        super.init(main: main)
        let heading = UI.label("Install \(file.lastPathComponent)", bold: true, size: 17)
        heading.setAccessibilityRole(.staticText)
        state.stringValue = "Installing \(file.lastPathComponent)… This can take a few minutes."
        back = UI.button("Back", self, #selector(goBack))
        back.keyEquivalent = "\u{1b}"
        back.isEnabled = false
        let stack = UI.column([heading, state, UI.caption("Activity:"), logScroll, UI.row([back])])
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

    // The log holds focus while it runs, so the screen reader stays put; Back takes it if it fails.
    override var initialFocus: NSView? { log }
    override var controls: [NSControl] { [] }

    override func appeared() {
        main.setStatus("Installing \(file.lastPathComponent)…", announce: true)
        main.beginBusy()
        var folder: String?
        var program: String?
        Runner.run(Paths.helper, ["install", file.path], onLine: { [weak self] line in
            let text = line.hasPrefix("sommelier: ") ? String(line.dropFirst("sommelier: ".count)) : line
            self?.log.append(text)
            if let rest = text.after("Installed into ") { folder = rest }
            if let rest = text.after("The game's program is ") { program = rest }
        }) { [weak self] status, _, err in
            guard let self else { return }
            self.main.endBusy()
            switch status {
            case 0:
                self.finished(program: program)
            case 3:
                self.chooseProgram(in: folder)
            default:
                let reason = Messages.clean(err)
                self.stopped("Installing did not finish.")
                UI.alert("Installing did not finish", reason.isEmpty ? "The activity log says what happened." : reason,
                         style: .warning, in: self.window)
            }
        }
    }

    /// Installed and set up: on to the game's page.
    private func finished(program: String?) {
        Runner.json(["games", "--json"], as: GameList.self) { [weak self] result in
            guard let self else { return }
            let game = program.flatMap { exe in
                (try? result.get())?.games.first { $0.id.caseInsensitiveCompare(exe) == .orderedSame }
            }
            guard let game else {
                self.stopped("The game is installed and set up.")
                return
            }
            self.main.showGame(game)
            self.main.setStatus("\(game.name) is installed and set up. Choose Play to start it.", announce: true)
        }
    }

    /// Installed, but which program is the game is the player's call.
    private func chooseProgram(in folder: String?) {
        state.stringValue = "The game is installed, but Sommelier could not tell which program is the game."
        main.setStatus("Choose the game's program.", announce: true)
        let panel = NSOpenPanel()
        panel.message = "The game is installed. Choose its program (the .exe file that starts the game)."
        panel.prompt = "Choose"
        panel.allowedContentTypes = [UTType(filenameExtension: "exe") ?? .data]
        panel.allowsMultipleSelection = false
        panel.canChooseDirectories = false
        if let folder { panel.directoryURL = URL(fileURLWithPath: folder, isDirectory: true) }
        guard panel.runModal() == .OK, let url = panel.url else {
            stopped("The game is installed\(folder.map { " in \($0)" } ?? ""), but not set up. Add it with Add a Non-Steam Game when you know its program.")
            return
        }
        main.showGame(Game.new(exe: url))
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
}

private extension String {
    /// The rest of a helper line that starts with prefix, without its closing full stop.
    func after(_ prefix: String) -> String? {
        guard hasPrefix(prefix) else { return nil }
        let rest = dropFirst(prefix.count)
        return String(rest.hasSuffix(".") ? rest.dropLast() : rest)
    }
}
