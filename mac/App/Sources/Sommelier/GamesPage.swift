// The first page: every game Sommelier can set up or has set up, one line each with its state. Return or Details
// opens the selected game; Add a Non-Steam Game picks one already installed outside Steam; Install a Game from Windows
// Installer installs one from its installer or archive.
import AppKit
import UniformTypeIdentifiers

final class GamesPage: PageView, NSTableViewDataSource, NSTableViewDelegate {
    private let table = NSTableView()
    private var details: NSButton!
    private var install: NSButton!
    private var add: NSButton!
    private var voices: NSButton!
    private var refresh: NSButton!
    private let notes = UI.label("")
    private var games: [Game] = []
    private var placeholder: String? = "Loading games…"

    override init(main: MainWindow) {
        super.init(main: main)
        let heading = UI.label("Games", bold: true, size: 15)

        let column = NSTableColumn(identifier: .init("game"))
        column.resizingMask = .autoresizingMask
        table.addTableColumn(column)
        table.headerView = nil
        table.dataSource = self
        table.delegate = self
        table.allowsEmptySelection = false
        table.usesAlternatingRowBackgroundColors = true
        table.doubleAction = #selector(openSelected)
        table.target = self
        table.setAccessibilityLabel("Games")
        let scroll = NSScrollView()
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.borderType = .bezelBorder

        details = UI.button("Details", self, #selector(openSelected))
        details.keyEquivalent = "\r"
        install = UI.button("Install a Game from Windows Installer…", self, #selector(installGame))
        add = UI.button("Add a Non-Steam Game…", self, #selector(addGame))
        voices = UI.button("Voices…", self, #selector(openVoices))
        refresh = UI.button("Refresh", self, #selector(reload))

        notes.isHidden = true
        let stack = UI.column([heading, scroll, UI.row([details, add, install, voices, refresh]), notes])
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.topAnchor.constraint(equalTo: topAnchor),
            stack.bottomAnchor.constraint(equalTo: bottomAnchor),
            stack.leadingAnchor.constraint(equalTo: leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor),
            scroll.leadingAnchor.constraint(equalTo: stack.leadingAnchor, constant: 16),
            scroll.trailingAnchor.constraint(equalTo: stack.trailingAnchor, constant: -16),
            notes.trailingAnchor.constraint(lessThanOrEqualTo: stack.trailingAnchor, constant: -16),
        ])
        scroll.setContentHuggingPriority(.defaultLow, for: .vertical)
        scroll.heightAnchor.constraint(greaterThanOrEqualToConstant: 160).isActive = true
    }

    required init?(coder: NSCoder) { fatalError() }

    override var initialFocus: NSView? { table }
    override var controls: [NSControl] { [table, details, add, install, voices, refresh] }

    func load(selecting id: String? = nil) {
        placeholder = "Loading games…"
        games = []
        table.reloadData()
        details.isEnabled = false
        main.setStatus("Looking for games…")
        Runner.json(["games", "--json"], as: GameList.self) { [weak self] result in
            guard let self else { return }
            switch result {
            case .success(let list):
                self.games = list.games
                self.placeholder = list.games.isEmpty ? "No games yet. Choose Add a Non-Steam Game to set up one already installed, or Install a Game from Windows Installer to install one." : nil
                var lines: [String] = []
                if !list.steamFound {
                    lines.append("Steam isn't installed, so only non-Steam games you add are listed.")
                } else if let problem = list.steamProblem {
                    lines.append("Steam's games could not be read, so they are not listed: \(problem) Choose Refresh to try again.")
                }
                self.notes.stringValue = lines.joined(separator: "\n")
                self.notes.isHidden = lines.isEmpty
                self.table.reloadData()
                let row = self.games.firstIndex { $0.id == id } ?? 0
                if !self.games.isEmpty {
                    self.table.selectRowIndexes([row], byExtendingSelection: false)
                    self.table.scrollRowToVisible(row)
                }
                self.details.isEnabled = !self.games.isEmpty
                let count = list.games.count
                self.main.setStatus(count == 1 ? "1 game." : "\(count) games.")
            case .failure(let error):
                self.placeholder = "The games could not be listed."
                self.table.reloadData()
                self.main.setStatus("The games could not be listed.")
                UI.alert("The games could not be listed", error.message, style: .warning, in: self.window)
            }
        }
    }

    // MARK: Table

    func numberOfRows(in tableView: NSTableView) -> Int {
        placeholder != nil ? 1 : games.count
    }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let id = NSUserInterfaceItemIdentifier("cell")
        let cell = tableView.makeView(withIdentifier: id, owner: self) as? NSTableCellView ?? {
            let c = NSTableCellView()
            c.identifier = id
            let text = NSTextField(labelWithString: "")
            text.translatesAutoresizingMaskIntoConstraints = false
            text.lineBreakMode = .byTruncatingTail
            c.addSubview(text)
            c.textField = text
            NSLayoutConstraint.activate([
                text.leadingAnchor.constraint(equalTo: c.leadingAnchor, constant: 4),
                text.trailingAnchor.constraint(equalTo: c.trailingAnchor, constant: -4),
                text.centerYAnchor.constraint(equalTo: c.centerYAnchor),
            ])
            return c
        }()
        cell.textField?.stringValue = placeholder ?? line(games[row])
        return cell
    }

    func tableView(_ tableView: NSTableView, shouldSelectRow row: Int) -> Bool { true }

    private func line(_ g: Game) -> String {
        "\(g.name), \(g.isSteam ? "Steam" : "non-Steam"), \(g.stateWord)"
    }

    // MARK: Actions

    @objc private func openSelected() {
        guard !main.busy, placeholder == nil, table.selectedRow >= 0, table.selectedRow < games.count else { return }
        main.showGame(games[table.selectedRow])
    }

    @objc private func installGame() {
        guard !main.busy else { return }
        let panel = NSOpenPanel()
        panel.message = "Choose the game's installer (an .exe or .msi file), or an archive it came in (.zip, .7z or .rar)."
        panel.prompt = "Install"
        panel.allowedContentTypes = InstallPage.fileTypes
        panel.allowsMultipleSelection = false
        panel.canChooseDirectories = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        main.showInstall(url)
    }

    @objc private func addGame() {
        guard !main.busy else { return }
        let panel = NSOpenPanel()
        panel.message = "Choose the game's Windows program (the .exe file you would run on Windows)."
        panel.prompt = "Choose"
        panel.allowedContentTypes = [UTType(filenameExtension: "exe") ?? .data]
        panel.allowsMultipleSelection = false
        panel.canChooseDirectories = false
        guard panel.runModal() == .OK, let url = panel.url else { return }
        if let known = games.first(where: { !$0.isSteam && $0.id.caseInsensitiveCompare(url.path) == .orderedSame }) {
            main.showGame(known)
        } else {
            main.showGame(Game.new(exe: url))
        }
    }

    @objc private func openVoices() {
        guard !main.busy else { return }
        main.showVoices()
    }

    @objc private func reload() {
        guard !main.busy else { return }
        let id = table.selectedRow >= 0 && table.selectedRow < games.count ? games[table.selectedRow].id : nil
        load(selecting: id)
    }
}
