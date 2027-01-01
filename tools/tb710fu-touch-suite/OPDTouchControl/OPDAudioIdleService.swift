// SPDX-License-Identifier: BSD-2-Clause-Patent
import Combine
import Foundation
import Security
import ServiceManagement
import notify

enum OPDAudioIdleStatus: Equatable, Sendable {
    case off, ready, pending, enabled, unavailable

    var title: String {
        switch self {
        case .off: return "已关闭"
        case .ready: return "尚无注册记录，开启时申请系统批准"
        case .pending: return "等待系统批准，尚未启用"
        case .enabled: return "已获系统批准"
        case .unavailable: return "无法核验音频助手或系统状态，请刷新或重新安装"
        }
    }

    func accepts(_ enable: Bool) -> Bool {
        enable ? self == .off || self == .ready : self == .enabled || self == .pending
    }

    var canToggle: Bool { self == .enabled || accepts(true) }
}

enum OPDAudioIdlePackage {
    static let label = "org.unixnu.opd-audio-idle"
    static let program = "Contents/MacOS/tb710fu-audiomxd-guard"
    static let plistName = label + ".plist"

    // A first lookup on macOS 27 can return notFound for a missing BTM
    // record even after parsing the embedded daemon's plist. Verify the
    // actual files separately. Only ServiceManagement can grant approval.
    static func resolve(_ value: SMAppService.Status, intact: @autoclosure () -> Bool) -> OPDAudioIdleStatus {
        switch value {
        case .notFound: return intact() ? .ready : .unavailable
        case .notRegistered: return intact() ? .off : .unavailable
        case .requiresApproval: return .pending
        case .enabled: return .enabled
        @unknown default: return .unavailable
        }
    }

    static func matches(_ plist: [String: Any]) -> Bool {
        plist["Label"] as? String == label && plist["Program"] == nil &&
        plist["BundleProgram"] as? String == program &&
        plist["ProgramArguments"] as? [String] == ["tb710fu-audiomxd-guard", "--guard"]
    }

    static func intact() -> Bool {
        let root = Bundle.main.bundleURL.resolvingSymlinksInPath()
        let file = root.appendingPathComponent("Contents/Library/LaunchDaemons/" + plistName)
        let helper = root.appendingPathComponent(program)
        guard Bundle.main.bundleIdentifier == "org.unixnu.OPDTouchControl",
              file.resolvingSymlinksInPath().path == file.path,
              helper.resolvingSymlinksInPath().path == helper.path,
              (try? file.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true,
              (try? helper.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile) == true,
              FileManager.default.isExecutableFile(atPath: helper.path),
              let data = try? Data(contentsOf: file),
              let dict = try? PropertyListSerialization.propertyList(from: data, format: nil) as? [String: Any],
              matches(dict) else { return false }
        var code: SecStaticCode?
        guard SecStaticCodeCreateWithPath(root as CFURL, [], &code) == errSecSuccess, let code else { return false }
        return SecStaticCodeCheckValidity(code, SecCSFlags(rawValue: kSecCSCheckNestedCode), nil) == errSecSuccess
    }

    // Read-only. Never register services on launch or from the command line.
    static func diagnostic() -> String {
        let value = SMAppService.daemon(plistName: plistName).status
        let valid = intact()
        return "service=\(value.rawValue) package=\(valid ? 1 : 0) state=\(resolve(value, intact: valid))"
    }
}

protocol OPDAudioIdleSystem: Sendable {
    func status() async -> OPDAudioIdleStatus
    func setRegistered(_ enable: Bool) async throws
}

// Keep ServiceManagement's synchronous calls off the UI thread. Nothing is
// registered, inspected or opened when OPD starts or a preview is constructed.
private actor OPDAudioIdleDaemon: OPDAudioIdleSystem {
    private lazy var daemon = SMAppService.daemon(plistName: OPDAudioIdlePackage.plistName)

    func status() -> OPDAudioIdleStatus {
        OPDAudioIdlePackage.resolve(daemon.status, intact: OPDAudioIdlePackage.intact())
    }

    func setRegistered(_ enable: Bool) throws {
        if enable { try daemon.register() }
        else { try daemon.unregister() }
    }
}

@MainActor
final class OPDAudioIdleService: ObservableObject {
    @Published private(set) var status: OPDAudioIdleStatus?
    @Published private(set) var busy = false
    @Published private(set) var issue: String?
    private var refreshRequested = false
    private let system: any OPDAudioIdleSystem
    private let release: @MainActor () -> Void
    private let openSettings: @MainActor () -> Void

    init(system: any OPDAudioIdleSystem,
         release: @escaping @MainActor () -> Void,
         openSettings: @escaping @MainActor () -> Void) {
        self.system = system
        self.release = release
        self.openSettings = openSettings
    }

    convenience init() {
        self.init(system: OPDAudioIdleDaemon(),
                  release: { OPDAudioIdleService.requestRelease() },
                  openSettings: { SMAppService.openSystemSettingsLoginItems() })
    }

    // This one-way hint can only shorten a hold. It carries no state and
    // never queries or starts the daemon on the keyboard's audio queue.
    nonisolated static func requestRelease() {
        _ = notify_post("org.unixnu.opd-audio-idle.release")
    }

    func openLoginItems() {
        guard !busy, status == .pending else { return }
        openSettings()
    }

    @discardableResult
    func refresh() -> Task<Void, Never>? {
        guard !busy else { refreshRequested = true; return nil }
        return perform(nil)
    }

    // Called only by the user's switch or withdrawal button. The operation
    // belongs to this model, so closing the window cannot orphan the result.
    @discardableResult
    func setEnabled(_ enable: Bool) -> Task<Void, Never>? {
        guard !busy, status?.accepts(enable) == true else { return nil }
        if !enable { release() }
        return perform(enable)
    }

    private func perform(_ enable: Bool?) -> Task<Void, Never> {
        busy = true
        issue = nil
        return Task { @MainActor [self] in
            defer { busy = false }
            var cancelled = false
            var errorCode: Int?
            // System Settings may already have changed the registration.
            if let enable, await system.status().accepts(enable) {
                do {
                    try Task.checkCancellation()
                    try await system.setRegistered(enable)
                } catch is CancellationError {
                    cancelled = true
                } catch {
                    let failure = error as NSError
                    errorCode = failure.code
                    cancelled = failure.domain == NSCocoaErrorDomain && failure.code == NSUserCancelledError
                        || failure.domain == NSOSStatusErrorDomain && failure.code == -60006 // errAuthorizationCanceled
                        || Task.isCancelled
                }
            }
            // Even a failed registration may now require approval. A return
            // from Settings during a read invalidates that snapshot.
            var latest: OPDAudioIdleStatus
            repeat {
                refreshRequested = false
                latest = await system.status()
            } while refreshRequested
            if latest != status { status = latest }
            guard let enable, latest.accepts(enable) else { return }
            if cancelled { issue = "操作已取消。" }
            else if let errorCode {
                issue = enable ? "系统未能注册音频助手（错误 \(errorCode)）。" : "系统未能移除音频助手（错误 \(errorCode)）。"
            } else { issue = "系统尚未确认变更，请刷新状态。" }
        }
    }
}
