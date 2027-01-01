import AppKit
import SwiftUI
import Combine
import CoreWLAN

private let regionTint = Color(nsColor: NSColor(name: nil) { appearance in
    if appearance.bestMatch(from: [.aqua, .darkAqua]) == .darkAqua {
        return NSColor(srgbRed: 0.29, green: 0.84, blue: 0.80, alpha: 1)
    }
    return NSColor(srgbRed: 0.02, green: 0.45, blue: 0.46, alpha: 1)
})

private struct CountryList: View {
    @Binding var selection: String
    @Environment(\.dismiss) private var dismiss
    @State private var query = ""

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack {
                Text("选择实际所在地").font(.title2.bold())
                Spacer()
                Button("取消") { dismiss() }.keyboardShortcut(.cancelAction)
            }
            TextField("输入地区名称或两位代码", text: $query).textFieldStyle(.roundedBorder)
            List(Country.codes.filter {
                query.isEmpty || Country.label($0).localizedCaseInsensitiveContains(query)
            }, id: \.self) { code in
                Button {
                    selection = code
                    dismiss()
                } label: {
                    HStack {
                        Text(Country.label(code))
                        Spacer()
                        if selection == code { Image(systemName: "checkmark").foregroundStyle(regionTint) }
                    }.frame(height: 34).contentShape(Rectangle())
                }.buttonStyle(.plain)
            }
        }.padding(20).frame(width: 364, height: 438)
    }
}

struct Dashboard: View {
    @State private var sample: Snapshot?

    @State private var recent: [String]
    @State private var saved: String?
    init(snapshot: Snapshot? = Snapshot.read(), history: [String]? = nil, initial: String? = nil) {
        _sample = State(initialValue: snapshot)
        _recent = State(initialValue: Preference.recent(history ?? UserDefaults.standard.stringArray(forKey: Preference.historyKey) ?? []))
        _saved = State(initialValue: initial ?? Preference.saved())
    }
    @State private var pick = ""
    @State private var showList = false
    @State private var error = ""
    @State private var sending = false
    @State private var confirm = false
    @State private var recheck = false
    @State private var desired = "00"
    @Environment(\.scenePhase) private var phase
    private let refresh = Timer.publish(every: 2, on: .main, in: .common).autoconnect()

    private func reload() {
        sample = Snapshot.read()
        saved = Preference.saved()
    }
    private func choose(_ code: String, once: Bool = false) {
        recheck = once
        desired = code
        confirm = true
    }
    private func apply() {
        let code = desired
        guard let live = Snapshot.read(),
              !live.persistent || code == "00" || (live.supportsManual && live.phase != .waiting) else {
            error = "设备状态已变化，请刷新后重试。"
            reload()
            return
        }
        let source: String
        if recheck {
            guard !live.persistent, live.canRequest, let value = Country.value(code) else {
                error = "当前无法重新识别，请刷新后再试。"
                return
            }
            source = "do shell script \"/usr/sbin/sysctl -w kern.tb710fu_wifi_region=\(value)\" with administrator privileges"
        } else {
            guard let command = Preference.script(code, submit: live.persistent) else { return }
            source = command
        }
        sending = true
        defer { sending = false; reload() }
        guard let script = NSAppleScript(source: source) else { error = "无法启动系统授权。"; return }
        var details: NSDictionary?
        script.executeAndReturnError(&details)
        if let details {
            error = (details[NSAppleScript.errorNumber] as? Int) == -128 ? "已取消授权。" : "未能完成设置，请核对已保存和实际生效的地区。"
            return
        }
        if recheck {
            error = ""
            if live.linked, let after = Snapshot.read(), after.linked, after.phase == .queued,
               after.request == code, after.applied == "00" {
                if let wifi = CWWiFiClient.shared().interface(withName: "en0") { wifi.disassociate() }
                else { error = "未找到无线接口。请从 Wi-Fi 菜单断开后重试。" }
            }
            return
        }
        guard Preference.saved() == code else { error = "未能核实保存的设置。"; return }
        if code != "00" {
            recent = Preference.recent(recent, adding: code)
            UserDefaults.standard.set(recent, forKey: Preference.historyKey)
        }
        error = ""
        pick = ""
    }

    private func metric(_ value: String, _ name: String, _ color: Color) -> some View {
        VStack(alignment: .leading, spacing: 5) {
            Text(name).font(.callout).foregroundStyle(.secondary)
            Text(value).font(.system(size: 27, weight: .semibold, design: .rounded))
                .foregroundStyle(color).monospacedDigit()
        }.frame(maxWidth: .infinity, alignment: .leading)
    }

    private func card<C: View>(@ViewBuilder _ contents: () -> C) -> some View {
        VStack(alignment: .leading, spacing: 14, content: contents)
            .frame(maxWidth: .infinity, alignment: .leading).padding(17)
            .background(.background, in: RoundedRectangle(cornerRadius: 15))
            .overlay(RoundedRectangle(cornerRadius: 15).stroke(.quaternary))
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            HStack(spacing: 12) {
                Image(systemName: "wifi").font(.system(size: 23, weight: .bold)).foregroundStyle(.white)
                    .frame(width: 48, height: 48).background(regionTint.gradient, in: RoundedRectangle(cornerRadius: 13))
                VStack(alignment: .leading, spacing: 3) {
                    Text("无线地区").font(.title.bold())
                    Text("TB710FU   /   WCN7850").font(.caption.weight(.medium)).foregroundStyle(.secondary)
                }
                Spacer()
                Button { reload(); error = "" } label: {
                    Label("刷新", systemImage: "arrow.clockwise")
                }.controlSize(.large)
            }
            if let s = sample {
                card {
                    HStack(alignment: .center) {
                        VStack(alignment: .leading, spacing: 5) {
                            Text("实际生效地区").foregroundStyle(.secondary)
                            Text(Country.label(s.applied)).font(.title2.bold())
                        }
                        Spacer()
                        Text(!s.persistent ? "兼容模式" : s.preference == nil ? "自动识别" : "手动选择")
                            .font(.callout.weight(.semibold)).foregroundStyle(regionTint)
                            .padding(.horizontal, 11).padding(.vertical, 6).background(regionTint.opacity(0.12), in: Capsule())
                    }
                    Divider()
                    HStack {
                        Text(s.accessPoint == nil ? "附近标注" : "热点标注").foregroundStyle(.secondary)
                        Text(s.accessPoint ?? s.observed ?? "—").font(.body.monospaced())
                        Spacer()
                        Text("固件上报").foregroundStyle(.secondary)
                        Text(s.table ?? s.detected ?? "—").font(.body.monospaced())
                        Spacer()
                        Text("驱动目标").foregroundStyle(.secondary)
                        Text(s.target ?? s.preference ?? s.request ?? "—").font(.body.monospaced())
                    }
                    Text(s.message).font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                }
                card {
                    Text("5 GHz 信道").font(.headline)
                    HStack(spacing: 16) {
                        metric("\(s.active5)", "可主动探测", regionTint)
                        metric("\(s.passive5)", "仅被动监听", .primary)
                        metric("\(s.upperActive.count) / 5", "149–165 可主动", .primary)
                    }
                    if !s.upperActive.isEmpty {
                        Text("高频段可主动探测  " + s.upperActive.map(String.init).joined(separator: "、"))
                            .foregroundStyle(.secondary).font(.callout)
                    } else {
                        Text("149–165 暂不可主动探测，可能找不到该频段的隐藏网络。")
                            .font(.callout).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                    }
                }
                card {
                    let available = !s.persistent || (s.supportsManual && s.phase != .waiting)
                    HStack {
                        Text("启动时使用").font(.headline)
                        Spacer()
                        Text(saved == nil ? "设置不可读" : saved == "00" ? "自动识别" : Country.label(saved ?? ""))
                            .font(.body.weight(.medium)).foregroundStyle(regionTint)
                    }
                    HStack(spacing: 9) {
                        Button { showList = true } label: {
                            HStack {
                                Text(pick.isEmpty ? "选择实际所在地" : Country.label(pick)).lineLimit(1)
                                Spacer()
                                Image(systemName: "chevron.up.chevron.down").font(.caption)
                            }
                        }.frame(maxWidth: .infinity).disabled(!available || sending)
                        Button(s.persistent ? "应用并保存" : "保存设置") { choose(pick) }
                            .buttonStyle(.borderedProminent)
                            .disabled(!available || pick.isEmpty || sending)
                    }.controlSize(.large)
                    if !s.persistent && s.control {
                        Button(s.linked ? "仅本次断开并识别" : "仅本次重新识别") { choose(pick, once: true) }
                            .disabled(!s.canRequest || pick.isEmpty || sending)
                    }
                    if !recent.isEmpty { Text("最近使用").font(.callout).foregroundStyle(.secondary) }
                    HStack(spacing: 7) {
                        Button("自动") { choose("00") }
                            .disabled(sending || (saved == "00" && s.preference == nil &&
                                                  (!s.persistent || (s.request == nil && s.applied != "00") || s.busy)))
                            .help("恢复自动识别")
                        ForEach(recent, id: \.self) { code in
                            Button { choose(code) } label: {
                                Text(code).font(.body.monospaced().weight(.semibold))
                                    .foregroundStyle(saved == code ? regionTint : .primary)
                                    .frame(minWidth: 21)
                            }.disabled(!available || sending)
                             .accessibilityLabel("切换到" + Country.label(code)).help(Country.label(code))
                        }
                        Spacer(minLength: 0)
                    }.controlSize(.large)
                    Text(!s.persistent ? "当前内核不支持持久切换。保存后需启动 pl534 或更新版本，才能使用新设置。" :
                         (saved != nil && saved != (s.preference ?? "00")) ? "已保存的选择与驱动不同，请重新应用或检查开机服务。" :
                         "设置适用于本机所有用户，重启后保留。可用信道和功率以固件实际返回的规则为准。")
                        .foregroundStyle(.secondary).font(.callout).fixedSize(horizontal: false, vertical: true)
                    if !error.isEmpty { Text(error).foregroundStyle(.orange).font(.callout).fixedSize(horizontal: false, vertical: true) }
                }
            } else {
                ContentUnavailableView("未读到无线状态", systemImage: "wifi.exclamationmark",
                                       description: Text("请在 TB710FU 上打开 Wi-Fi 后刷新。"))
                    .frame(height: 310)
            }
        }.padding(22).frame(width: 508)
        .background(Color(nsColor: .windowBackgroundColor))
        .tint(regionTint)
        .onReceive(refresh) { _ in if phase == .active && !sending { reload() } }
        .sheet(isPresented: $showList) { CountryList(selection: $pick) }
        .alert(recheck ? "仅本次核对地区？" : desired == "00" ? "使用自动识别？" : "切换到\(Country.label(desired))？", isPresented: $confirm) {
            Button("取消", role: .cancel) { }
            Button("确认并授权") { apply() }
        } message: {
            Text(recheck ? "旧内核只会核对地区。已连接时会断开 Wi-Fi 和 SSH，再尝试识别。不会修改启动设置。"
                 : sample?.persistent == true
                 ? "请按实际所在地选择。授权后会保存设置。切换信道规则可能中断当前网络，固件也可能拒绝请求。"
                 : "本次只保存开机设置，现有内核的地区不会改变。")
        }
    }
}

private final class AppDelegate: NSObject, NSApplicationDelegate {
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
}

#if !REGION_RENDER
@main
enum Entry {
    @MainActor static func main() {
        if CommandLine.arguments.dropFirst().contains("--status") {
            guard let snapshot = Snapshot.read(), let data = try? JSONEncoder().encode(snapshot) else {
                print("{\"available\":false}")
                exit(1)
            }
            print(String(decoding: data, as: UTF8.self))
            exit(0)
        }
        RegionApp.main()
    }
}

#endif

struct RegionApp: App {
    @NSApplicationDelegateAdaptor(AppDelegate.self) private var delegate

    var body: some Scene {
        Window("无线地区", id: "region") { Dashboard() }
            .windowResizability(.contentSize)
    }
}
