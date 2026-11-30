// The voices: which Mac voice, and how fast, speaks for each Windows voice when a game asks for speech as audio.
// Each change is written to voices.txt at once through `sommelier voices --set`, which games pick up from their
// next line. Try It speaks a sample with the voice and speed chosen.
import AVFoundation
import AppKit

final class VoicesPage: PageView, NSTableViewDataSource, NSTableViewDelegate {
    private var back: NSButton!
    private let table = NSTableView()
    private let voicePopup = NSPopUpButton()
    private var allLanguages: NSButton!
    private var ownSpeed: NSButton!
    private let speed = NSSlider(value: 50, minValue: 0, maxValue: 100, target: nil, action: nil)
    private var tryIt: NSButton!
    private let source = UI.label("")
    private var list: VoiceList?
    private var popupIDs: [String?] = []
    private var pendingRate: DispatchWorkItem?
    /// Changes waiting to be written. They are written one at a time, in order, so a quick run of changes cannot
    /// overtake one another or write voices.txt at the same moment.
    private var writes: [(String, [String])] = []
    private var writing = false
    private let synth = AVSpeechSynthesizer()

    override init(main: MainWindow) {
        super.init(main: main)
        back = UI.button("Back", self, #selector(goBack))
        back.keyEquivalent = "\u{1b}"
        let heading = UI.label("Voices", bold: true, size: 17)
        let intro = UI.label("Games that make their own audio, such as positional voices, speak with these. Everything else goes to your screen reader, in its own voice. Changes take effect from a game's next line.")

        let column = NSTableColumn(identifier: .init("voice"))
        column.resizingMask = .autoresizingMask
        table.addTableColumn(column)
        table.headerView = nil
        table.dataSource = self
        table.delegate = self
        table.allowsEmptySelection = false
        table.setAccessibilityLabel("Windows voices")
        let scroll = NSScrollView()
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.borderType = .bezelBorder
        scroll.heightAnchor.constraint(equalToConstant: 110).isActive = true

        let voiceLabel = UI.caption("Mac voice:")
        voicePopup.target = self
        voicePopup.action = #selector(voiceChosen)
        voicePopup.setAccessibilityLabel("Mac voice")
        allLanguages = UI.checkbox("Show voices in every language", self, #selector(toggleLanguages))

        ownSpeed = UI.checkbox("Own speed", self, #selector(toggleOwnSpeed))
        let speedLabel = UI.caption("Speed:")
        speed.target = self
        speed.action = #selector(speedMoved)
        speed.altIncrementValue = 5
        speed.setAccessibilityLabel("Speed, 0 to 100, 50 is normal")
        speed.widthAnchor.constraint(greaterThanOrEqualToConstant: 220).isActive = true
        tryIt = UI.button("Try It", self, #selector(trySample))

        let stack = UI.column([
            back, heading, intro, scroll,
            UI.row([voiceLabel, voicePopup]), allLanguages,
            ownSpeed, UI.row([speedLabel, speed]), source, tryIt,
        ])
        stack.translatesAutoresizingMaskIntoConstraints = false
        addSubview(stack)
        NSLayoutConstraint.activate([
            stack.topAnchor.constraint(equalTo: topAnchor),
            stack.leadingAnchor.constraint(equalTo: leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: trailingAnchor),
            stack.bottomAnchor.constraint(lessThanOrEqualTo: bottomAnchor),
            scroll.leadingAnchor.constraint(equalTo: stack.leadingAnchor, constant: 16),
            scroll.trailingAnchor.constraint(equalTo: stack.trailingAnchor, constant: -16),
            intro.trailingAnchor.constraint(lessThanOrEqualTo: stack.trailingAnchor, constant: -16),
            source.trailingAnchor.constraint(lessThanOrEqualTo: stack.trailingAnchor, constant: -16),
        ])
        setEditorEnabled(false)
    }

    required init?(coder: NSCoder) { fatalError() }

    override var initialFocus: NSView? { table }
    override var controls: [NSControl] { [back, table, voicePopup, allLanguages, ownSpeed, speed, tryIt] }

    func load() {
        main.setStatus("Reading the voices…")
        reload { [weak self] in
            guard let self, let list = self.list, !list.voices.isEmpty else { return }
            self.table.selectRowIndexes([0], byExtendingSelection: false)
            self.showSelected()
            self.main.setStatus("Voices.")
        }
    }

    private func reload(then: (() -> Void)? = nil) {
        Runner.json(["voices", "--json"], as: VoiceList.self) { [weak self] result in
            guard let self else { return }
            switch result {
            case .success(let list):
                self.list = list
                let row = self.table.selectedRow
                self.table.reloadData()
                if row >= 0 && row < list.voices.count {
                    self.table.selectRowIndexes([row], byExtendingSelection: false)
                }
                then?()
            case .failure(let error):
                self.main.setStatus("The voices could not be read.")
                UI.alert("The voices could not be read", error.message, style: .warning, in: self.window)
            }
        }
    }

    private var selected: WindowsVoice? {
        guard let list, table.selectedRow >= 0, table.selectedRow < list.voices.count else { return nil }
        return list.voices[table.selectedRow]
    }

    private func setEditorEnabled(_ on: Bool) {
        [voicePopup, allLanguages, ownSpeed, tryIt].forEach { $0?.isEnabled = on }
        speed.isEnabled = on && ownSpeed.state == .on
    }

    // MARK: Table

    func numberOfRows(in tableView: NSTableView) -> Int { list?.voices.count ?? 0 }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        guard let v = list?.voices[row] else { return nil }
        let text = NSTextField(labelWithString: "\(displayName(v)): \(shortName(v.voiceName)), speed \(format(v.rate))")
        text.lineBreakMode = .byTruncatingTail
        let cell = NSTableCellView()
        cell.addSubview(text)
        cell.textField = text
        text.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            text.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 4),
            text.trailingAnchor.constraint(equalTo: cell.trailingAnchor, constant: -4),
            text.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
        ])
        return cell
    }

    func tableViewSelectionDidChange(_ notification: Notification) {
        showSelected()
    }

    private func displayName(_ v: WindowsVoice) -> String {
        v.isDefault ? "Sommelier (the default)" : v.name
    }

    /// "Karen (en-AU)" reads as "Karen" when it is the only installed voice of that name.
    private func shortName(_ listed: String) -> String {
        guard let list, let open = listed.range(of: " (") else { return listed }
        let name = String(listed[..<open.lowerBound])
        return list.installed.filter { $0.name == name }.count == 1 ? name : listed
    }

    private func format(_ rate: Double) -> String {
        rate == rate.rounded() ? String(Int(rate)) : String(format: "%.1f", rate)
    }

    // MARK: The selected voice

    private func showSelected() {
        guard let v = selected, let list else {
            setEditorEnabled(false)
            return
        }
        setEditorEnabled(true)
        fillPopup(for: v, list: list)
        ownSpeed.state = v.setRate != nil ? .on : .off
        speed.doubleValue = v.rate
        speed.isEnabled = ownSpeed.state == .on
        source.stringValue = speedSource(v)
    }

    private func speedSource(_ v: WindowsVoice) -> String {
        switch v.rateFrom {
        case "voices.txt": return "This voice has its own speed."
        case "Spoken Content": return "Its speed follows Spoken Content (System Settings, Accessibility, Spoken Content)."
        case "the Sommelier voice": return "Its speed follows the Sommelier voice."
        default: return "It speaks at normal speed."
        }
    }

    private func fillPopup(for v: WindowsVoice, list: VoiceList) {
        voicePopup.removeAllItems()
        popupIDs = []
        let systemName = list.installed.first { $0.id == list.systemVoice }.map { shortName($0.listed) } ?? "the system voice"
        voicePopup.addItem(withTitle: v.isDefault ? "Spoken Content voice (\(systemName))" : "Same as the Sommelier voice")
        popupIDs.append(nil)
        voicePopup.menu?.addItem(.separator())
        popupIDs.append(nil)
        let shown = list.installed.filter { m in
            allLanguages.state == .on || list.systemLanguage.isEmpty || m.primaryLanguage == list.systemLanguage
                || m.id == v.setVoice
        }
        for m in shown {
            voicePopup.addItem(withTitle: shortName(m.listed))
            popupIDs.append(m.id)
        }
        if let set = v.setVoice, let i = popupIDs.firstIndex(of: set) {
            voicePopup.selectItem(at: i)
        } else {
            voicePopup.selectItem(at: 0)
        }
    }

    // MARK: Changes

    @objc private func goBack() {
        flushPendingRate()
        synth.stopSpeaking(at: .immediate)
        main.showGames()
    }

    @objc private func toggleLanguages() {
        guard let v = selected, let list else { return }
        fillPopup(for: v, list: list)
    }

    @objc private func voiceChosen() {
        guard let v = selected else { return }
        let i = voicePopup.indexOfSelectedItem
        let id = i >= 0 && i < popupIDs.count ? popupIDs[i] : nil
        flushPendingRate()
        write(v.name, ["--voice", id ?? ""])
    }

    @objc private func toggleOwnSpeed() {
        guard let v = selected else { return }
        speed.isEnabled = ownSpeed.state == .on
        pendingRate?.cancel()
        pendingRate = nil
        write(v.name, ["--rate", ownSpeed.state == .on ? format(speed.doubleValue.rounded()) : ""])
    }

    @objc private func speedMoved() {
        guard let v = selected else { return }
        let value = speed.doubleValue.rounded()
        // One write once the slider settles, not one per arrow press.
        pendingRate?.cancel()
        var work: DispatchWorkItem!
        work = DispatchWorkItem { [weak self] in
            guard let self, !work.isCancelled else { return }
            if self.pendingRate === work { self.pendingRate = nil }
            self.write(v.name, ["--rate", self.format(value)])
        }
        pendingRate = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4, execute: work)
    }

    /// Writes a slider change still waiting, before another change to the same voice.
    private func flushPendingRate() {
        guard let work = pendingRate else { return }
        pendingRate = nil
        work.perform()
        work.cancel()
    }

    private func write(_ name: String, _ args: [String]) {
        writes.append((name, args))
        writeNext()
    }

    private func writeNext() {
        guard !writing, !writes.isEmpty else { return }
        writing = true
        let (name, args) = writes.removeFirst()
        // Held strongly, so changes still queued are written after the player leaves the page.
        Runner.run(Paths.helper, ["voices", "--set", name] + args) { [self] status, _, err in
            self.writing = false
            if status != 0 {
                self.writes.removeAll()
                UI.alert("The voice could not be changed", Messages.clean(err), style: .warning, in: self.window)
            }
            if !self.writes.isEmpty {
                self.writeNext()
                return
            }
            self.reload { [weak self] in
                guard let self, let v = self.selected else { return }
                self.source.stringValue = self.speedSource(v)
                if self.ownSpeed.state == .off {
                    self.speed.doubleValue = v.rate
                }
                self.main.setStatus("\(self.displayName(v)): \(self.shortName(v.voiceName)), speed \(self.format(v.rate)).")
            }
        }
    }

    @objc private func trySample() {
        guard let v = selected else { return }
        synth.stopSpeaking(at: .immediate)
        let u = AVSpeechUtterance(string: "This is how \(v.isDefault ? "the Sommelier voice" : v.name) sounds in games.")
        if let id = v.voiceId { u.voice = AVSpeechSynthesisVoice(identifier: id) }
        let rate = ownSpeed.state == .on ? speed.doubleValue : v.rate
        u.rate = Float(rate / 100)
        synth.speak(u)
    }
}
