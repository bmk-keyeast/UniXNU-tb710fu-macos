// SPDX-License-Identifier: BSD-2-Clause-Patent
import AppKit
import SwiftUI

private actor TBOutputWorker {
    func run(_ action: TBAudioCommand) throws -> TBAudioSnapshot {
        // A device change can take time. Drop a hidden page's queued read,
        // but always finish an explicit change even if the user leaves.
        if action == .refresh { try Task.checkCancellation() }
        return try action.run(TBSystemOutput())
    }
}

// The control window stays allocated after close. SwiftUI disappearance
// alone cannot stop polling, and another OPD window can become key.
@MainActor
final class TBOutputRefresh {
    var pageVisible = false { didSet { reconcile() } }
    var windowIsKey = false { didSet { reconcile() } }
    var appActive = false { didSet { reconcile() } }
    var systemSleeping = false { didSet { reconcile() } }
    private(set) var task: Task<Void, Never>?
    private let onForeground: @MainActor () -> Void
    private let read: @MainActor () async -> Void

    init(onForeground: @escaping @MainActor () -> Void = {},
         read: @escaping @MainActor () async -> Void) {
        self.onForeground = onForeground
        self.read = read
    }
    deinit { task?.cancel() }

    private func reconcile() {
        guard pageVisible && windowIsKey && appActive && !systemSleeping else {
            task?.cancel()
            task = nil
            return
        }
        guard task == nil else { return }
        task = Task { @MainActor [onForeground, read] in
            guard !Task.isCancelled else { return }
            onForeground()
            while !Task.isCancelled {
                await read()
                do { try await Task.sleep(for: .seconds(2), tolerance: .milliseconds(250)) }
                catch { return }
            }
        }
    }
}

@MainActor
final class TBOutputModel: ObservableObject {
    @Published private(set) var snapshot: TBAudioSnapshot?
    @Published private(set) var busy = false
    @Published private(set) var issue: String?
    private let worker = TBOutputWorker()
    private var revision: UInt64 = 0
    let idleService: OPDAudioIdleService
    lazy var polling = TBOutputRefresh(onForeground: { [weak self] in
        // Once on entry or return from System Settings, never on the HAL timer.
        self?.idleService.refresh()
    }) { [weak self] in await self?.update(.refresh) }

    init(snapshot: TBAudioSnapshot? = nil, idleService: OPDAudioIdleService? = nil) {
        self.snapshot = snapshot
        self.idleService = idleService ?? OPDAudioIdleService()
    }

    func update(_ command: TBAudioCommand) async {
        if busy { return }
        let change = command != .refresh
        if change {
            busy = true
            OPDAudioIdleService.requestRelease()
        }
        revision &+= 1
        let token = revision
        defer { if change { busy = false } }
        do {
            let value = try await worker.run(command)
            guard revision == token, change || !Task.isCancelled else { return }
            if value != snapshot { snapshot = value }
            if change || issue == TBAudioError.unavailable.message { issue = nil }
        } catch {
            guard revision == token, change || !Task.isCancelled else { return }
            issue = (error as? TBAudioError ?? .unavailable).message
            if !change { snapshot = nil }
        }
    }

    func refresh() {
        idleService.refresh()
        issue = nil
        Task { await update(.refresh) }
    }
}

@available(macOS 26.0, *)
private struct OPDAudioIdleSection: View {
    @ObservedObject var service: OPDAudioIdleService

    var body: some View {
        Section {
            Toggle(isOn: Binding(
                get: { service.status == .enabled },
                set: { service.setEnabled($0) }
            )) {
                VStack(alignment: .leading, spacing: 3) {
                    Text("锁屏音频省电")
                    Text(service.busy ? "正在检查系统状态…" : service.status?.title ?? "正在读取状态…")
                        .font(.subheadline).foregroundStyle(.secondary)
                }
            }
            .toggleStyle(.switch)
            .disabled(service.busy || service.status?.canToggle != true)
            if service.status == .pending {
                HStack {
                    Button("打开登录项设置") { service.openLoginItems() }
                    Spacer()
                    Button("撤销申请") { service.setEnabled(false) }
                }
                .disabled(service.busy)
            }
            if let issue = service.issue {
                Label(issue, systemImage: "exclamationmark.triangle")
                    .font(.callout).foregroundStyle(.orange)
            }
        } footer: {
            Text("仅在锁屏并息屏、没有播放声音且音频服务持续占用过高时，短暂暂停音频服务。锁屏后首次出声可能稍有延迟。")
        }
    }
}

@available(macOS 26.0, *)
struct TBOutputPanel: View {
    @ObservedObject var model: TBOutputModel

    var body: some View {
        Form {
            Section {
                if let state = model.snapshot {
                    if state.devices.isEmpty {
                        Label("暂未发现可用的输出设备", systemImage: "speaker.slash")
                    }
                    ForEach(state.devices) { device in
                        let selected = state.selection == device.id
                        Button {
                            if !selected { Task { await model.update(.select(device)) } }
                        } label: {
                            HStack(spacing: 12) {
                                Image(systemName: device.isBoard ? "hifispeaker.2" : "speaker.wave.2")
                                    .font(.title2).frame(width: 26)
                                    .foregroundStyle(selected ? Color.accentColor : .secondary)
                                VStack(alignment: .leading, spacing: 3) {
                                    Text(device.isBoard ? "平板扬声器与外屏" : device.name)
                                        .font(.body.weight(.medium))
                                        .lineLimit(2).truncationMode(.middle)
                                    Text(device.kind)
                                        .font(.subheadline).foregroundStyle(.secondary)
                                }
                                Spacer()
                                Image(systemName: selected ? "checkmark.circle.fill" : "circle")
                                    .font(.title2)
                                    .foregroundStyle(selected ? Color.accentColor : .secondary)
                            }
                            .padding(.vertical, 5)
                            .frame(minHeight: 44)
                            .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .accessibilityAddTraits(selected ? [.isSelected] : [])
                        .disabled(model.busy)
                    }
                } else if model.issue == nil {
                    ProgressView("正在读取系统输出…")
                }
            } header: {
                HStack {
                    Text("系统输出")
                    Spacer()
                    Button { model.refresh() } label: {
                        Label("刷新", systemImage: "arrow.clockwise")
                    }.disabled(model.busy)
                }
            } footer: {
                Text("使用 USB-C 耳机或扩展坞声卡时，在这里选择对应设备。应用内单独指定的输出保持不变。")
            }

            OPDAudioIdleSection(service: model.idleService)

            if let state = model.snapshot {
                Section {
                    if let enabled = state.dp.preferred {
                        Toggle("优先使用 DisplayPort 音频", isOn: Binding(
                            get: { enabled },
                            set: { on in Task { await model.update(.preferDp(on)) } }
                        ))
                        .toggleStyle(.switch)
                        .disabled(!state.onBoard || model.busy)
                    }
                    LabeledContent("音频路径") {
                        Text(state.onBoard ? state.dp.explanation : (state.selection == nil ? "未选定系统输出" : "当前使用其他输出"))
                            .multilineTextAlignment(.trailing)
                    }
                    LabeledContent("外屏画面", value: state.dp.video ? "已启用" : "未启用")
                    if state.dp.video {
                        LabeledContent("外屏 48 kHz 立体声", value: state.dp.lpcm ? "支持" : "未确认")
                    }
                } header: {
                    Text("平板与外屏")
                } footer: {
                    if state.dp.preferred == nil {
                        Text("启用外屏音频需要带 tb710fu-dp=2 或 3 的内核启动配置。")
                    } else if !state.onBoard {
                        Text("先选择“平板扬声器与外屏”，再选择声音是否跟随外屏。")
                    } else {
                        Text("关闭后使用平板扬声器，外屏继续显示。该偏好在本次启动内有效。")
                    }
                }
            }
            if let problem = model.issue {
                Section { Label(problem, systemImage: "exclamationmark.triangle").foregroundStyle(.orange) }
            }
        }
        .formStyle(.grouped)
    }
}
