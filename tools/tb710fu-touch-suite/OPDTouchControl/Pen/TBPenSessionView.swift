// SPDX-License-Identifier: BSD-2-Clause-Patent
import AppKit
import SwiftUI

@MainActor
protocol TBPenDriver: AnyObject {
    var changed: (() -> Void)? { get set }
    var running: Bool { get }
    var trusted: Bool { get }
    var desktopReady: Bool { get }
    var restorePending: Bool { get }
    var hasCompanion: Bool { get }
    var statusText: String { get }
    var metricText: String { get }
    func requestPermission()
    func begin(clicks: Bool, strict: Bool) -> Bool
    func configure(clicks: Bool, strict: Bool)
    func stop()
    func pause()
    func showPaper() -> Bool
}

extension OPDPenSession: TBPenDriver {}

// The desktop store owns this model. Views can observe it without creating
// another event tap, and the login-window keyboard never enables it.
@MainActor
final class TBPenAssistModel: ObservableObject {
    let session: TBPenDriver
    private let defaults: UserDefaults?
    @Published var clicks: Bool {
        didSet { if oldValue != clicks { save("Clicks", clicks) } }
    }
    @Published var split: Bool {
        didSet { if oldValue != split { save("Split", split) } }
    }
    @Published private(set) var allowed = false
    @Published private(set) var companion = false
    @Published private(set) var paperFailed = false
    private var enabled = false
    private var suspended = true
    private var systemSleeping = false
    private var changing = false
    private var retry: Task<Void, Never>?
    private var delay = 1

    init(driver: TBPenDriver, defaults: UserDefaults?) {
        self.session = driver
        self.defaults = defaults
        clicks = defaults?.object(forKey: "TB.PenAssist.Clicks") as? Bool ?? true
        split = defaults?.object(forKey: "TB.PenAssist.Split") as? Bool ?? true
        session.changed = { [weak self] in
            guard let self else { return }
            self.objectWillChange.send()
            if !self.changing && !self.session.running { self.retryLater() }
        }
    }
    convenience init() { self.init(driver: OPDPenSession(), defaults: .standard) }

    private func save(_ key: String, _ value: Bool) {
        defaults?.set(value, forKey: "TB.PenAssist." + key)
        if session.running { session.configure(clicks: clicks, strict: clicks && split) }
    }

    func follow(pen: Bool, paused: Bool) {
        enabled = pen
        suspended = paused
        delay = 1
        refresh()
    }

    // The driver can close its tap on WillSleep before the desktop receives
    // a lock or a display notification. Its completion must not start a retry.
    func systemSleepChanged(_ sleeping: Bool) {
        guard sleeping != systemSleeping else { return }
        systemSleeping = sleeping
        delay = 1
        refresh()
    }

    private var canRun: Bool { enabled && !suspended && !systemSleeping }

    // An authorization change, HID service publication or wake can arrive
    // after the switch notification. One pending retry, none when paused.
    private func retryLater() {
        guard canRun, retry == nil, !session.running else { return }
        let seconds = delay
        delay = min(15, delay * 2)
        retry = Task { @MainActor [weak self] in
            do { try await Task.sleep(for: .seconds(seconds)) } catch { return }
            guard let self, !Task.isCancelled else { return }
            self.retry = nil
            self.refresh()
        }
    }

    func refresh() {
        guard !changing else { return }
        changing = true
        defer { changing = false }
        retry?.cancel()
        retry = nil
        if !canRun {
            if enabled { session.pause() } else { session.stop() }
            return
        }
        if session.restorePending { session.stop() }
        let permission = session.trusted
        let separate = session.hasCompanion
        if allowed != permission { allowed = permission }
        if companion != separate { companion = separate }
        guard permission, !separate, session.desktopReady, !session.restorePending else {
            session.pause()
            retryLater()
            return
        }
        if session.running || session.begin(clicks: clicks, strict: clicks && split) {
            delay = 1
        } else { retryLater() }
    }

    func showPaper() { paperFailed = !session.showPaper() }
}

@available(macOS 26.0, *)
struct TBPenSessionView: View {
    @ObservedObject var model: TBPenAssistModel
    let enabled: Bool

    private var session: TBPenDriver { model.session }
    private var status: String {
        if session.restorePending { return session.statusText }
        if !enabled { return "随手写笔开启" }
        if model.companion { return "请退出独立版 TBPenPressure" }
        if !model.allowed { return "等待辅助功能授权" }
        return session.statusText
    }

    var body: some View {
        Section("系统笔压与双击") {
            HStack {
                Label(status, systemImage: session.running ? "checkmark.circle.fill" : "pencil.tip")
                    .foregroundStyle(session.running ? Color.green : Color.primary)
                    .fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 8)
                if session.restorePending {
                    Button("恢复落点") { session.stop(); model.refresh() }
                } else if enabled && !model.allowed && !model.companion {
                    Button("去授权…") { session.requestPermission(); model.refresh() }
                        .help("请在辅助功能中允许 OPDTouchControl")
                } else {
                    Button("打开试笔纸") { model.showPaper() }.disabled(!session.running)
                }
            }
            Toggle("双击容错", isOn: $model.clicks)
                .toggleStyle(.switch).disabled(!enabled)
            if model.clicks {
                Toggle("明显错开的两次落笔分开计数", isOn: $model.split)
                    .toggleStyle(.switch).disabled(!enabled)
            }
            if session.running && !session.metricText.isEmpty {
                Text(session.metricText).monospacedDigit().font(.caption)
                    .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            if model.paperFailed {
                Text("无法打开试笔纸，请检查显示区域。").foregroundStyle(.orange)
            }
            Text(enabled && !model.allowed && !model.companion
                 ? "请在辅助功能中允许 OPDTouchControl。授权后，系统笔压会随手写笔自动开启。"
                 : "开启手写笔后，内置笔的压感可用于其他应用。锁屏和息屏时暂停，回到桌面后自动恢复。")
                .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
        }
    }
}
