import AppKit
import Darwin

struct HeadsetRefresh: Equatable {
    let activeHz: Double
    let selectableHz: [Int]
    let ownerID: String
    var ownsIndex = false

    // Classify the visual mode only. Physics uses the full provider rate.
    var selectedMode: Int? {
        let matches = selectableHz.filter { abs(Double($0) - activeHz) < 0.1 }
        return matches.count == 1 ? matches.first : nil
    }
}

protocol HeadsetRefreshProvider {
    var confirmedRequest: Bool { get }
    func readRefresh() -> HeadsetRefresh?
    // Complete on the main thread after the provider finishes mode negotiation.
    func requestRefresh(_ hz: Int, completion: @escaping () -> Void)
}

extension HeadsetRefreshProvider { var confirmedRequest: Bool { true } }

private struct GorillaDisplayReadback {
    private let file: URL

    private let picoPID: pid_t?
    init(directory: URL, picoPID: pid_t? = nil) {
        self.picoPID = picoPID
        file = directory.appendingPathComponent(picoPID.map { "pico-index-display-v1-\($0)" } ?? "gorilla-display-v1")
    }

    func readRefresh(now: Date, newerThan: Date = .distantPast) -> HeadsetRefresh? {
        guard let metadata = try? FileManager.default.attributesOfItem(atPath: file.path),
              metadata[.type] as? FileAttributeType == .typeRegular,
              let modified = metadata[.modificationDate] as? Date,
              modified > newerThan, (0..<3).contains(now.timeIntervalSince(modified)),
              let handle = try? FileHandle(forReadingFrom: file)
        else { return nil }
        defer { try? handle.close() }
        guard let bytes = try? handle.read(upToCount: 32),
              let record = String(data: bytes, encoding: .ascii), record.last == "\n"
        else { return nil }

        let fields = record.dropLast().split(separator: " ", omittingEmptySubsequences: false)
        guard fields.count == 2, fields[0].range(of: #"^[1-9][0-9]{0,3}(?:\.[0-9]{1,6})?\z"#, options: .regularExpression) != nil,
              let hz = Double(fields[0]), (1...1000).contains(hz),
              let pid = Int32(fields[1]), pid > 0,
              record == "\(fields[0]) \(pid)\n", kill(pid, 0) == 0
        else { return nil }

        if let picoPID {
            guard pid == picoPID, [80.0,90,120,144].contains(where: { abs(hz - $0) < 0.1 }) else { return nil }
            return HeadsetRefresh(activeHz: hz, selectableHz: [], ownerID: "pico-index:\(pid)")
        }
        // A verified rate supplies one value. Switching requires an owner that can
        // advertise its supported modes and return the confirmed result.
        return HeadsetRefresh(activeHz: hz, selectableHz: [], ownerID: "xr:\(pid)")
    }

}

// Both Status launch modes use the same read-only route evidence.
final class HeadsetRefreshReadback: HeadsetRefreshProvider {
    private let directory: URL
    private let generic: GorillaDisplayReadback
    private let picoProcesses: () -> Set<pid_t>
    private let now: () -> Date
    private var lastPicoProcesses: Set<pid_t>?
    private var hadConfirmedPicoIndex = false
    private var genericNewerThan = Date.distantPast

    static func runningPicoProcesses() -> Set<pid_t> {
        Set(NSRunningApplication.runningApplications(withBundleIdentifier: "com.bytedance.StreamingAssistant.desktop")
            .map(\.processIdentifier))
    }

    init(directory: URL, picoProcesses: @escaping () -> Set<pid_t> = HeadsetRefreshReadback.runningPicoProcesses,
         now: @escaping () -> Date = Date.init) {
        self.directory = directory
        self.picoProcesses = picoProcesses
        self.now = now
        generic = GorillaDisplayReadback(directory: directory)
    }

    func readRefresh() -> HeadsetRefresh? {
        let time = now()
        let processes = picoProcesses()
        if let lastPicoProcesses, processes != lastPicoProcesses {
            genericNewerThan = time
        }
        lastPicoProcesses = processes

        if processes.count == 1, let pid = processes.first, pid > 0,
           let external = GorillaDisplayReadback(directory: directory, picoPID: pid).readRefresh(now: time) {
            hadConfirmedPicoIndex = true
            return external
        }
        if hadConfirmedPicoIndex {
            // The last generic heartbeat may still describe the previous route.
            hadConfirmedPicoIndex = false
            genericNewerThan = time
        }
        return generic.readRefresh(now: time, newerThan: genericNewerThan)
    }

    func requestRefresh(_ hz: Int, completion: @escaping () -> Void) {
        completion()
    }
}

struct PhysicsRatePreference {
    let directory: URL
    private var file: URL { directory.appendingPathComponent("gorilla-physics-v1") }

    func read(previous: Int) -> Int {
        do {
            let handle = try FileHandle(forReadingFrom: file)
            defer { try? handle.close() }
            guard let bytes = try handle.read(upToCount: 2), bytes.count == 1,
                  let byte = bytes.first, (49...52).contains(byte)
            else { return previous }
            return Int(byte) - 48
        } catch CocoaError.fileNoSuchFile {
            return 1
        } catch {
            return previous
        }
    }

    func write(divisor: Int) throws {
        guard (1...4).contains(divisor) else { throw CocoaError(.fileWriteInapplicableStringEncoding) }
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true,
                                                attributes: [.posixPermissions: 0o700])
        try Data([UInt8(48 + divisor)]).write(to: file, options: .atomic)
    }

    static func label(hz: Double, divisor: Int = 1) -> String {
        let localized = Double(hz) / Double(divisor)
        return localized.formatted(.number.precision(.fractionLength(0...2))) + " Hz"
    }
}

// Keep the full Hz title for accessibility and draw the number under the row's Hz heading.
final class RateBubble: NSButton {
    override var intrinsicContentSize: NSSize {
        let width = (number as NSString).size(withAttributes: [.font: face]).width
        return NSSize(width: max(38, ceil(width) + 16), height: 38)
    }
    private var number: String { String(title.dropLast(3)) }
    private var face: NSFont { .systemFont(ofSize: 13, weight: state == .on ? .bold : .medium) }
    override func draw(_ dirtyRect: NSRect) {
        let fill = isHighlighted ? 0x50657A : state == .on ? 0x394859 : 0x19212C
        NSColor(srgbRed: CGFloat(fill >> 16)/255, green: CGFloat((fill >> 8) & 255)/255,
                blue: CGFloat(fill & 255)/255, alpha: isEnabled ? 1 : 0.5).setFill()
        NSBezierPath(roundedRect: bounds, xRadius: 19, yRadius: 19).fill()
        let attrs: [NSAttributedString.Key: Any] = [.font: face, .foregroundColor: NSColor.white.withAlphaComponent(isEnabled ? 1 : 0.5)]
        let text = number as NSString
        let size = text.size(withAttributes: attrs)
        text.draw(at: NSPoint(x: bounds.midX - size.width/2, y: bounds.midY - size.height/2), withAttributes: attrs)
    }
}

private final class VideoBackground: NSView {
    override func draw(_ dirtyRect: NSRect) {
        window?.backgroundColor.setFill()
        dirtyRect.fill()
    }
}

// Versioned command contract shared by the desktop monitor and dashboard.
struct VideoRateChoice: Codable, Equatable {
    let value: Int
    let label: String
    let hz: Double
}
struct SharedVideoState: Codable, Equatable {
    let appKey: String
    let session: String
    let revision: Int
    let confirmedHz: Double?
    let preview: Bool
    let displayOwner: String?
    let displayChoices: [Int]
    let selectedDisplay: Int?
    let pendingDisplay: Bool
    let divisor: Int
    let physicsChoices: [VideoRateChoice]
    let status: String
    let advancedSettings: Bool
    // Refresh ownership is narrower than full compositor/driver capability.
    // A generic XR heartbeat never proves which driver owns the headset.
    let displayRoute: String
}
struct SharedVideoCommand: Codable {
    let appKey: String
    let session: String
    let revision: Int
    let op: String
    let value: Int
}
struct SharedVideoReceipt: Codable {
    let result: String
    let state: SharedVideoState
}

final class ApplicationVideoSettings: NSWindowController, NSWindowDelegate {
    static let appKey = "steam.app.1533390"
    private let sharedSession = UUID().uuidString
    private var sharedRevision = 0

    // One authority per runtime UI session. Neither surface owns a separate
    // preference or fabricates an effective rate.
    func sharedState() -> SharedVideoState {
        precondition(Thread.isMainThread)
        sync()
        return snapshot()
    }
    private func snapshot() -> SharedVideoState {
        let hz = refresh?.activeHz ?? previewHz
        let choices = (1...4).map { d in
            VideoRateChoice(value: d, label: String(PhysicsRatePreference.label(hz: hz, divisor: d).dropLast(3)), hz: hz / Double(d))
        }
        return SharedVideoState(appKey: Self.appKey, session: sharedSession, revision: sharedRevision,
            confirmedHz: refresh?.activeHz, preview: refresh == nil, displayOwner: refresh?.ownerID,
            displayChoices: refresh?.ownsIndex == true ? refresh!.selectableHz : [],
            selectedDisplay: refresh?.ownsIndex == true ? refresh?.selectedMode : nil,
            pendingDisplay: pending != nil, divisor: divisor, physicsChoices: choices, status: status.stringValue,
            advancedSettings: advancedSettings,
            displayRoute: refresh?.ownsIndex == true ? "native-index-display" :
                refresh?.ownerID.hasPrefix("pico-index:") == true ? "pico-external-display" :
                refresh != nil ? "unclassified-xr" : "unavailable")
    }

    // Caller must send the exact session/revision it rendered. A stale action
    // cannot accidentally select a different displayed rate after takeover.
    // Saved physics preference is not a claim that a game tick has run.
    func submitShared(_ command: SharedVideoCommand) -> SharedVideoReceipt {
        precondition(Thread.isMainThread)
        sync()
        func receipt(_ result: String) -> SharedVideoReceipt {
            SharedVideoReceipt(result: result, state: snapshot())
        }
        guard command.appKey == Self.appKey else { return receipt("denied") }
        guard command.session == sharedSession, command.revision == sharedRevision else { return receipt("stale") }
        switch command.op {
        case "setAdvancedSettings":
            guard command.value == 0 || command.value == 1 else { return receipt("denied") }
            let requested = command.value == 1
            if advancedSettings == requested { return receipt("unchanged") }
            do {
                try FileManager.default.createDirectory(at: preference.directory, withIntermediateDirectories: true,
                                                        attributes: [.posixPermissions: 0o700])
                try Data([requested ? 49 : 48]).write(to: advancedFile, options: .atomic)
                guard readAdvanced(previous: !requested) == requested else { return receipt("rejected") }
                advancedSettings = requested
                draw()
                return receipt("saved")
            } catch { return receipt("rejected") }
        case "setPhysicsDivisor":
            guard advancedSettings, (1...4).contains(command.value) else { return receipt("denied") }
            if divisor == command.value { return receipt("unchanged") }
            do {
                try preference.write(divisor: command.value)
                guard preference.read(previous: 0) == command.value else {
                    feedback = "Could not confirm the saved physics preference."
                    draw(); return receipt("rejected")
                }
                divisor = command.value
                feedback = nil
                draw()
                return receipt("saved")
            } catch {
                feedback = "Could not save the physics update rate."
                draw()
                return receipt("rejected")
            }
        case "setDisplayHz":
            guard pending == nil, let live = refresh, live.ownsIndex,
                  live.selectableHz.contains(command.value), modes.contains(command.value) else { return receipt("denied") }
            restoredOwner = live.ownerID
            if live.selectedMode == command.value {
                feedback = nil
                remember(command.value)
                draw()
                return receipt(feedback == nil ? "confirmed" : "rejected")
            }
            request(command.value, restoring: false)
            return receipt(pending != nil ? "pending" : feedback == nil && refresh?.selectedMode == command.value ? "confirmed" : "rejected")
        default:
            return receipt("denied")
        }
    }
    private func command(_ op: String, _ value: Int, revision: Int) -> SharedVideoCommand {
        SharedVideoCommand(appKey: Self.appKey, session: sharedSession, revision: revision, op: op, value: value)
    }

    private let display: HeadsetRefreshProvider
    private let preference: PhysicsRatePreference
    private let visualRates = NSStackView()
    private let physicsRates = NSStackView()
    private var physicsRow: NSStackView?
    private let status = NSTextField(wrappingLabelWithString: "")
    private let previewHz = 144.0
    private var refresh: HeadsetRefresh?
    private var pending: UUID?
    private var restoredOwner: String?
    private let modes = [80,90,120,144]
    private var modeFile: URL { preference.directory.appendingPathComponent("index-refresh-v1") }
    private func savedMode() -> Int? {
        guard let handle = try? FileHandle(forReadingFrom: modeFile) else { return nil }
        defer { try? handle.close() }
        guard let data = try? handle.read(upToCount: 4) else { return nil }
        return modes.first { Data(String($0).utf8) == data }
    }
    private func remember(_ hz: Int) {
        do {
            try FileManager.default.createDirectory(at: preference.directory, withIntermediateDirectories: true,
                                                    attributes: [.posixPermissions: 0o700])
            try Data(String(hz).utf8).write(to: modeFile, options: .atomic)
        } catch {
            feedback = "The headset rate is active but could not be saved."
        }
    }
    private var divisor = 1
    private var advancedSettings = false
    private var advancedFile: URL { preference.directory.appendingPathComponent("steamvr-advanced-v1") }
    private func readAdvanced(previous: Bool) -> Bool {
        do {
            let handle = try FileHandle(forReadingFrom: advancedFile)
            defer { try? handle.close() }
            guard let data = try handle.read(upToCount: 2), data.count == 1 else { return previous }
            if data == Data([48]) { return false }
            if data == Data([49]) { return true }
            return previous
        } catch CocoaError.fileNoSuchFile { return false }
        catch { return previous }
    }
    private var didDraw = false
    private var feedback: String?
    private var timer: Timer?

    init(directory: URL, display: HeadsetRefreshProvider) {
        self.display = display
        preference = PhysicsRatePreference(directory: directory)
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 578, height: 242),
                              styleMask: [.titled, .closable], backing: .buffered, defer: false)
        window.appearance = NSAppearance(named: .darkAqua)
        window.backgroundColor = NSColor(srgbRed: 0.055, green: 0.079, blue: 0.11, alpha: 1)
        window.contentView = VideoBackground(frame: window.contentView!.bounds)
        window.title = "Per-Application Video Settings"
        super.init(window: window)

        window.delegate = self
        window.isReleasedWhenClosed = false
        window.center()
        let appTitle = NSTextField(labelWithString: "Gorilla Tag")
        appTitle.font = .systemFont(ofSize: 18, weight: .semibold)
        let physicsRow = row(label: "Physics Rate (Hz)", controls: physicsRates)
        self.physicsRow = physicsRow
        physicsRow.isHidden = true
        let rows = NSStackView(views: [
            appTitle,
            row(label: "Refresh Rate (Hz)", controls: visualRates),
            physicsRow,
            status,
        ])
        rows.orientation = .vertical
        rows.detachesHiddenViews = true
        rows.alignment = .leading
        rows.spacing = 18
        rows.translatesAutoresizingMaskIntoConstraints = false
        status.textColor = .secondaryLabelColor
        if let content = window.contentView {
            content.addSubview(rows)
            NSLayoutConstraint.activate([
                rows.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 24),
                rows.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -24),
                rows.topAnchor.constraint(equalTo: content.topAnchor, constant: 24),
                rows.bottomAnchor.constraint(lessThanOrEqualTo: content.bottomAnchor, constant: -20),
                status.widthAnchor.constraint(equalTo: rows.widthAnchor),
            ])
        }
    }

    required init?(coder: NSCoder) { nil }

    private func row(label: String, controls: NSStackView) -> NSStackView {
        let title = NSTextField(labelWithString: label)
        title.widthAnchor.constraint(equalToConstant: 176).isActive = true
        controls.orientation = .horizontal
        controls.spacing = 6
        controls.setAccessibilityLabel(label)
        let row = NSStackView(views: [title, controls])
        row.orientation = .horizontal
        row.alignment = .centerY
        row.heightAnchor.constraint(equalToConstant: 38).isActive = true
        row.spacing = 12
        return row
    }

    override func showWindow(_ sender: Any?) {
        sync()
        super.showWindow(sender)
        if timer == nil {
            let timer = Timer(timeInterval: 0.25, repeats: true) { [weak self] _ in self?.sync() }
            RunLoop.main.add(timer, forMode: .common)
            self.timer = timer
        }
    }

    func windowWillClose(_ notification: Notification) {
        timer?.invalidate()
        timer = nil
    }

    func sync() {
        let live = display.readRefresh()
        let saved = preference.read(previous: divisor)
        let advanced = readAdvanced(previous: advancedSettings)
        guard !didDraw || live != refresh || saved != divisor || advanced != advancedSettings else { return }
        advancedSettings = advanced
        if live != refresh { feedback = nil }
        if live?.ownsIndex != refresh?.ownsIndex || live?.ownerID != refresh?.ownerID {
            pending = nil
        }
        if live?.ownsIndex != true || live?.ownerID != refresh?.ownerID { restoredOwner = nil }
        refresh = live
        divisor = saved
        if let live, live.ownsIndex, live.selectedMode != nil, restoredOwner != live.ownerID, pending == nil {
            let savedHz = savedMode()
            if savedHz == nil || live.selectableHz.contains(savedHz ?? 0) { restoredOwner = live.ownerID }
            if let hz = savedHz, hz != live.selectedMode, live.selectableHz.contains(hz) {
                request(hz, restoring: true)
                return
            }
        }
        draw()
    }

    private func draw() {
        didDraw = true
        sharedRevision += 1
        let activeHz = refresh?.activeHz ?? previewHz
        let available = refresh?.selectableHz ?? []
        if refresh?.ownsIndex == true && available.count > 1 {
            replace(visualRates, views: available.map {
                bubble(hz: Double($0), tag: $0, selected: refresh?.selectedMode == $0, action: #selector(changeRefresh(_:)))
            })
        } else {
            let label = PhysicsRatePreference.label(hz: activeHz)
            replace(visualRates, views: [NSTextField(labelWithString: refresh == nil ? "\(label) preview" : label)])
        }
        // Advanced mode is a presentation preference ONLY. Never reset
        // or rewrite the independently persisted gameplay divisor here.
        physicsRow?.isHidden = !advancedSettings
        replace(physicsRates, views: advancedSettings ? (1...4).map {
            bubble(hz: activeHz, divisor: $0, tag: $0, selected: $0 == divisor, action: #selector(changePhysics(_:)))
        } : [])
        if let feedback {
            status.stringValue = feedback
        } else if pending != nil {
            status.stringValue = "Waiting for the headset to confirm the change…"
        } else if refresh == nil {
            status.stringValue = advancedSettings ? "Rates shown for a 144 Hz preview. Your selection scales with the headset refresh rate when Gorilla Tag starts." : "Refresh rate shown for a 144 Hz preview."
        } else {
            status.stringValue = ""
        }
    }

    private func replace(_ stack: NSStackView, views: [NSView]) {
        for view in stack.arrangedSubviews {
            stack.removeArrangedSubview(view)
            view.removeFromSuperview()
        }
        for view in views { stack.addArrangedSubview(view) }
    }

    private func bubble(hz: Double, divisor: Int = 1, tag: Int, selected: Bool, action: Selector) -> NSButton {
        let button = RateBubble(title: PhysicsRatePreference.label(hz: hz, divisor: divisor), target: self, action: action)
        button.setButtonType(.pushOnPushOff)
        button.isBordered = false
        button.setAccessibilityLabel(button.title)
        button.state = selected ? .on : .off
        button.tag = tag
        button.isEnabled = pending == nil || action == #selector(changePhysics(_:))
        return button
    }

    @objc private func changePhysics(_ sender: NSButton) {
        let shown = sharedRevision
        sync()
        guard advancedSettings, physicsRates.arrangedSubviews.contains(sender), shown == sharedRevision else { return }
        _ = submitShared(command("setPhysicsDivisor", sender.tag, revision: shown))
    }

    @objc private func changeRefresh(_ sender: NSButton) {
        let shown = sharedRevision
        sync()
        guard visualRates.arrangedSubviews.contains(sender), shown == sharedRevision else { return }
        _ = submitShared(command("setDisplayHz", sender.tag, revision: shown))
    }

    private func request(_ hz: Int, restoring: Bool) {
        let token = UUID()
        pending = token
        feedback = nil
        draw()
        let finish = { [weak self] in
            guard let self, self.pending == token else { return }
            self.sync()
            guard self.pending == token else { return }
            self.pending = nil
            self.feedback = self.display.confirmedRequest && self.refresh?.selectedMode == hz ? nil : "The headset refresh rate could not be changed."
            if !restoring && self.feedback == nil && self.refresh?.ownsIndex == true { self.remember(hz) }
            self.draw()
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 5, execute: finish)
        display.requestRefresh(hz, completion: finish)
    }
}
