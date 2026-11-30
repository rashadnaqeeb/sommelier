// The Sommelier app. On opening it installs the helper, the Windows DLLs and the scripts it carries into
// ~/Library/Application Support/Sommelier when they differ from what is there (games' launch options and
// launchers point there, so they keep working when the app moves), then shows the games. An installer or archive
// opened with the app (Finder's Open With, or dropped on its icon) is installed as with Install a Game from Windows
// Installer.
import AppKit

final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuItemValidation {
    var main: MainWindow!
    /// Set once the payload is installed; a file opened before then waits in pendingOpen.
    private var ready = false
    private var pendingOpen: URL?

    func applicationDidFinishLaunching(_ notification: Notification) {
        buildMenu()
        main = MainWindow()
        main.showWindow(nil)
        installPayload { [weak self] in
            guard let self else { return }
            self.ready = true
            if let file = self.pendingOpen {
                self.pendingOpen = nil
                self.main.showInstall(file)
            } else {
                self.main.showGames()
            }
        }
    }

    func application(_ sender: NSApplication, open urls: [URL]) {
        guard let file = urls.first else { return }
        guard ready else {
            pendingOpen = file
            return
        }
        guard !main.busy, !UninstallPage.finished else {
            UI.alert("Sommelier is busy", "Wait for what it is doing to finish, then open \(file.lastPathComponent) again.", in: main.window)
            return
        }
        main.showInstall(file)
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    // MARK: Installing what the app carries

    private func installPayload(then: @escaping () -> Void) {
        guard let payload = Paths.payload else {
            if !FileManager.default.isExecutableFile(atPath: Paths.helper.path) {
                UI.alert("Sommelier is not installed",
                         "This copy of the app carries no helper, and none is installed. Build it with mac/build-app.sh, or run mac/install.sh.",
                         style: .critical, in: main.window)
            }
            then()
            return
        }
        let carried = (try? String(contentsOf: payload.appendingPathComponent("version"), encoding: .utf8)) ?? ""
        let installed = (try? String(contentsOf: Paths.support.appendingPathComponent("version"), encoding: .utf8)) ?? ""
        if carried == installed && FileManager.default.isExecutableFile(atPath: Paths.helper.path) {
            then()
            return
        }
        main.setStatus("Installing Sommelier's files…")
        Runner.run(URL(fileURLWithPath: "/bin/sh"), [payload.appendingPathComponent("install-payload.sh").path]) { [weak self] status, _, err in
            guard let self else { return }
            if status != 0 {
                UI.alert("Sommelier could not install its files",
                         Messages.clean(err).isEmpty ? "The install script failed (\(status))." : Messages.clean(err),
                         style: .critical, in: self.main.window)
                self.main.setStatus("Installing failed.")
            } else {
                self.main.setStatus("Installed version \(carried.split(separator: " ").first ?? "").")
            }
            then()
        }
    }

    // MARK: Menus

    private func buildMenu() {
        let bar = NSMenu()
        let appItem = NSMenuItem()
        bar.addItem(appItem)
        let app = NSMenu(title: "Sommelier")
        app.addItem(withTitle: "About Sommelier", action: #selector(NSApplication.orderFrontStandardAboutPanel(_:)), keyEquivalent: "")
        app.addItem(.separator())
        app.addItem(withTitle: "Install Command-Line Tool…", action: #selector(installCommand), keyEquivalent: "")
        app.addItem(withTitle: "Uninstall Sommelier…", action: #selector(uninstall), keyEquivalent: "")
        app.addItem(.separator())
        app.addItem(withTitle: "Hide Sommelier", action: #selector(NSApplication.hide(_:)), keyEquivalent: "h")
        app.addItem(withTitle: "Quit Sommelier", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        appItem.submenu = app

        let editItem = NSMenuItem()
        bar.addItem(editItem)
        let edit = NSMenu(title: "Edit")
        edit.addItem(withTitle: "Cut", action: #selector(NSText.cut(_:)), keyEquivalent: "x")
        edit.addItem(withTitle: "Copy", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        edit.addItem(withTitle: "Paste", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
        edit.addItem(withTitle: "Select All", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
        editItem.submenu = edit

        let windowItem = NSMenuItem()
        bar.addItem(windowItem)
        let window = NSMenu(title: "Window")
        window.addItem(withTitle: "Minimize", action: #selector(NSWindow.performMiniaturize(_:)), keyEquivalent: "m")
        window.addItem(withTitle: "Close", action: #selector(NSWindow.performClose(_:)), keyEquivalent: "w")
        windowItem.submenu = window
        NSApp.windowsMenu = window

        let helpItem = NSMenuItem()
        bar.addItem(helpItem)
        let help = NSMenu(title: "Help")
        help.addItem(withTitle: "Open Sommelier's Log", action: #selector(openLog), keyEquivalent: "")
        help.addItem(withTitle: "Open voices.txt", action: #selector(openVoicesFile), keyEquivalent: "")
        helpItem.submenu = help
        NSApp.helpMenu = help

        NSApp.mainMenu = bar
    }

    @objc private func installCommand() {
        Runner.run(URL(fileURLWithPath: "/bin/sh"), [Paths.linkScript.path]) { [weak self] status, out, err in
            let text = status == 0 ? out.trimmingCharacters(in: .whitespacesAndNewlines) : Messages.clean(err)
            UI.alert(status == 0 ? "The sommelier command is installed" : "The sommelier command could not be installed",
                     text + (status == 0 ? "\n\nIn Terminal, type sommelier for what it can do." : ""),
                     style: status == 0 ? .informational : .warning, in: self?.main.window)
        }
    }

    @objc private func uninstall() {
        guard !main.busy, !UninstallPage.finished else { return }
        let text = "Sommelier takes itself out of every game it set up (Steam games' launch options, game folders, launchers, Wine prefixes and CrossOver bottles), then deletes its files, your voice settings, its log and the sommelier command, and moves this app to the Trash.\n\nYour games, their saves and your CrossOver bottles stay. Quit any game running with Sommelier first."
        guard UI.alert("Are you sure you want to uninstall Sommelier?", text, buttons: ["Uninstall", "Cancel"],
                       style: .warning, destructive: true, in: main.window) == 0 else { return }
        main.showUninstall()
    }

    /// After an uninstall, the items that act on Sommelier's files are greyed out.
    func validateMenuItem(_ item: NSMenuItem) -> Bool {
        switch item.action {
        case #selector(installCommand), #selector(uninstall), #selector(openLog), #selector(openVoicesFile):
            return !UninstallPage.finished
        default:
            return true
        }
    }

    /// After an uninstall, the app's own settings go too (the window's place, kept by AppKit).
    func applicationWillTerminate(_ notification: Notification) {
        guard UninstallPage.finished, let id = Bundle.main.bundleIdentifier else { return }
        UserDefaults.standard.removePersistentDomain(forName: id)
        UserDefaults.standard.synchronize()
        try? FileManager.default.removeItem(at: Paths.home.appendingPathComponent("Library/Preferences/\(id).plist"))
        try? FileManager.default.removeItem(at: Paths.home.appendingPathComponent("Library/Saved Application State/\(id).savedState"))
    }

    @objc private func openLog() {
        if FileManager.default.fileExists(atPath: Paths.log.path) {
            NSWorkspace.shared.open(Paths.log)
        } else {
            UI.alert("No log yet", "Sommelier writes its log once a game has run with it.", in: main.window)
        }
    }

    @objc private func openVoicesFile() {
        let file = Paths.support.appendingPathComponent("voices.txt")
        NSWorkspace.shared.open([file], withApplicationAt: URL(fileURLWithPath: "/System/Applications/TextEdit.app"),
                                configuration: NSWorkspace.OpenConfiguration())
    }
}

let app = NSApplication.shared
let delegate = AppDelegate()
app.delegate = delegate
app.setActivationPolicy(.regular)
app.run()
