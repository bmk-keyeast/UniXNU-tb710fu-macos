// Manual selection or opt-in, address-checked dock discovery. CoreBluetooth owns the link and
// macOS owns the pairing dialog and bond. Never store an address or pen ID.
import AppKit
import Combine
import CoreBluetooth
import SwiftUI
import Darwin

// Anonymous summary of one manual or dock search. No names, addresses,
// peripheral UUIDs, service contents or manufacturer data leave CoreBluetooth.
private struct PenDiscoveryTally {
    var packets = 0, connectable = 0, named = 0, known = 0, hinted = 0, asleep = 0
    var close = 0, closeAnonymous = 0, closeHID = 0, closePenService = 0, closeOther = 0
    var nearPenName = 0
    var candidates = 0
    var state = "idle"
    var fromDock = false, fromSystem = false
    var initial: TBPenScanProgress?

    static func radio() -> TBPenScanProgress? {
        var bytes = [UInt8](repeating: 0, count: 512)
        var size = bytes.count
        guard sysctlbyname("kern.qbt_le_status", &bytes, &size, nil, 0) == 0,
              (2...bytes.count).contains(size), bytes[size - 1] == 0 else { return nil }
        return TBPenScanProgress(String(decoding: bytes.prefix(size - 1), as: UTF8.self))
    }

    mutating func observe(_ local: String?, cached: String?, services: [CBUUID],
                          strength: Int, canConnect: Bool?, hint: TBPenHint?) {
        packets += 1
        if canConnect == true { connectable += 1 }
        if local != nil || cached != nil { named += 1 }
        if hint?.model != nil { known += 1 }
        if hint != nil {
            hinted += 1
            if canConnect == false { asleep += 1 }
        }
        guard (-58 ... -1).contains(strength), canConnect != false else { return }
        close += 1
        if local == nil && cached == nil { closeAnonymous += 1 }
        if services.contains(CBUUID(string: "1812")) { closeHID += 1 }
        if services.contains(where: TBPenHint.services.contains) { closePenService += 1 }
        if [local, cached].contains(where: { item in
            guard let key = item?.lowercased() else { return false }
            return key.contains("pen") || key.contains("stylus") || key.contains("联想") || key.contains("笔")
        }) { nearPenName += 1 }
        if hint == nil && !services.isEmpty { closeOther += 1 }
    }

    // Keep a single file and write only at state transitions, not per beacon.
    mutating func save(_ phase: String, model: TBPenModel? = nil) {
        state = phase
        let root = URL(fileURLWithPath: NSHomeDirectory())
            .appendingPathComponent("Library/Caches/org.unixnu.OPDTouchControl.Pen", isDirectory: true)
        var info = stat()
        guard mkdir(root.path, 0o700) == 0 || errno == EEXIST, lstat(root.path, &info) == 0,
              info.st_mode & S_IFMT == S_IFDIR, info.st_uid == getuid(), info.st_mode & 0o077 == 0 else { return }
        var result: [String: Any] = ["phase": phase, "fromDock": fromDock, "fromSystem": fromSystem, "packets": packets, "connectable": connectable,
            "named": named, "known": known, "hinted": hinted, "asleep": asleep,
            "close": close, "closeAnonymous": closeAnonymous, "closeHID": closeHID,
            "closePenService": closePenService, "nearPenName": nearPenName, "closeOther": closeOther,
            "candidates": candidates, "verified": model?.name ?? ""]
        if let initial, let current = Self.radio(), current.pen >= initial.pen,
           current.extended >= initial.extended, current.errors >= initial.errors {
            result["radioMode"] = current.mode
            result["radioPen"] = current.pen - initial.pen
            result["radioExtended"] = current.extended - initial.extended
            result["radioErrors"] = current.errors - initial.errors
            if let value = current.matched, let old = initial.matched, value >= old {
                result["dockMatch"] = value - old
            }
            if let value = current.other, let old = initial.other, value >= old {
                result["dockOther"] = value - old
            }
            if let value = current.linked, let old = initial.linked, value >= old {
                result["dockLinks"] = value - old
            }
            if let value = current.tipMatched, let old = initial.tipMatched, value >= old {
                result["tipMatch"] = value - old
            }
            if let value = current.tipOther, let old = initial.tipOther, value >= old {
                result["tipOther"] = value - old
            }
            if let value = current.tipLinked, let old = initial.tipLinked, value >= old {
                result["tipLinks"] = value - old
            }
        }
        let file = root.appendingPathComponent("discovery.json")
        if let data = try? JSONSerialization.data(withJSONObject: result, options: [.sortedKeys]) {
            try? data.write(to: file, options: .atomic)
        }
    }
}

@MainActor
final class LenovoPenConnection: NSObject, ObservableObject,
                                         @preconcurrency CBCentralManagerDelegate,
                                         @preconcurrency CBPeripheralDelegate {
    struct Candidate: Identifiable {
        let peripheral: CBPeripheral
        let hint: TBPenHint
        let rssi: Int?
        var name: String { hint.model?.name ?? "可能的联想笔（待核实）" }
        var detail: String { rssi.map { "\($0) dBm" } ?? "系统已连接" }
        var id: UUID { peripheral.identifier }
    }

    @Published private(set) var candidates: [Candidate] = []
    @Published private(set) var message = "开启蓝牙，取下笔。用笔尖点「查找原装笔」，让笔尖靠近屏幕几秒。"
    @Published private(set) var active = false {
        didSet {
            if oldValue != active { TBPenBattery.shared.setPairingActive(active) }
        }
    }
    @Published private(set) var needsBluetoothAccess = false
    @Published private(set) var verified: TBPenModel?
    @Published private(set) var scanning = false
    private var tally = PenDiscoveryTally()
    private var manager: CBCentralManager?
    private var target: CBPeripheral?
    private var expected: TBPenModel?
    private var identified: TBPenModel?
    // CoreBluetooth can deliver a local name and a connectable packet
    // separately. Keep only recognized hints for this manual search.
    private var hints: [UUID: TBPenHint] = [:]
    private var sawAdvertisement = false
    private var sawSleepingPen = false
    private var timeout: DispatchWorkItem?
    private var proLink: Task<Void, Never>?
    private var systemModel: TBPenModel?

    func systemModelChanged(_ value: TBPenModel?) {
        systemModel = value
        refreshProfile()
    }

    private var proConnected: Bool {
        (verified == .pro && target?.state == .connected) || systemModel == .pro
    }

    private func refreshProfile() {
        // Both entry points verify Lenovo PnP first. Renew one lease for
        // the verified physical link, never on a name or an address alone.
        if !proConnected {
            if let proLink {
                proLink.cancel()
                self.proLink = nil
                _ = OPDTelemetryBridge.setPenProLink(false)
            }
            return
        }
        guard proLink == nil, OPDTelemetryBridge.setPenProLink(true) else { return }
        proLink = Task { @MainActor [weak self] in
            while !Task.isCancelled {
                do { try await Task.sleep(for: .seconds(30)) } catch { return }
                guard !Task.isCancelled, self?.proConnected == true else { return }
                _ = OPDTelemetryBridge.setPenProLink(true)
            }
        }
    }
    private var pairingRequested = false
    private var hid: CBService?
    private let infoID = CBUUID(string: "180A")
    private let pnpID = CBUUID(string: "2A50")
    private let hidID = CBUUID(string: "1812")
    private let reportMap = CBUUID(string: "2A4B")
    private let batteryID = CBUUID(string: "180F")

    private var trigger = TBPenDockTrigger()
    private weak var dockReader: OPDTelemetryBridge?
    private var dockCandidate: Candidate?
    private var linkStart: TBPenScanProgress?
    private var dockTask: Task<Void, Never>?
    private var awaitingDock: Bool { active && tally.fromDock && dockReader != nil }

    private var stillDocked: Bool {
        guard let dockReader else { return false }
        return TBPenStatus(dockReader.readPenStatus()).dockReady
    }

    func stopDockSearch() {
        trigger = TBPenDockTrigger()
        if active && tally.fromDock { cancel("已停止吸附连接。") }
    }

    func observeDock(_ status: TBPenStatus, allowed: Bool, reader: OPDTelemetryBridge) {
        let begin = trigger.begin(status, allowed: allowed)
        if awaitingDock && (!allowed || status.mask == 0 || status.dock.state.fault ||
                            ((status.mask ?? 0) > 0 && !status.dockPeerPresent)) {
            cancel("笔已取下或笔座无法确认地址，已停止吸附查找。")
            return
        }
        guard begin, !active, manager == nil, TBPenBattery.shared.verified == nil else { return }
        guard CBManager.authorization == .allowedAlways else {
            message = "请先点「查找原装笔」允许蓝牙访问，然后重新吸附。"
            return
        }
        beginSearch(dock: reader)
    }

    func search() { beginSearch(dock: nil) }

    private func beginSearch(dock: OPDTelemetryBridge?) {
        guard !active, manager == nil else { return }
        tally = PenDiscoveryTally()
        tally.fromDock = dock != nil
        dockReader = dock
        let access = CBManager.authorization
        if access == .denied || access == .restricted {
            explainBluetoothAccess(access)
            return
        }
        // Let CoreBluetooth present the system prompt on first use.
        needsBluetoothAccess = false
        active = true
        message = "等待蓝牙就绪…"
        manager = CBCentralManager(delegate: self, queue: .main)
        deadline(60, "等待系统蓝牙授权超时，请重新查找。")
    }

    private func endPairingMode() {
        guard pairingRequested else { return }
        pairingRequested = false
        _ = OPDTelemetryBridge.setPenPairing(false)
    }

    func panelClosed() {
        // A verified link belongs to the desktop session. Merely changing
        // settings tabs must not disconnect the pen.
        guard !tally.fromDock else { return }
        if active { cancel() }
    }

    func suspend() {
        if manager != nil { cancel() }
    }

    func cancel(_ text: String = "已停止。") {
        if manager != nil || active { tally.save("ended-" + tally.state) }
        endPairingMode()
        dockTask?.cancel()
        dockTask = nil
        dockCandidate = nil
        dockReader = nil
        linkStart = nil
        timeout?.cancel()
        timeout = nil
        if manager?.isScanning == true { manager?.stopScan() }
        scanning = false
        target?.delegate = nil
        if let target, manager?.state == .poweredOn, target.state != .disconnected {
            manager?.cancelPeripheralConnection(target)
        }
        manager?.delegate = nil
        manager = nil
        target = nil
        TBPenBattery.shared.selectVerified(nil, model: nil)
        hints.removeAll()
        expected = nil
        identified = nil
        verified = nil
        refreshProfile()
        sawAdvertisement = false
        sawSleepingPen = false
        hid = nil
        candidates = []
        active = false
        needsBluetoothAccess = false
        message = text
    }

    private func explainBluetoothAccess(_ access: CBManagerAuthorization) {
        cancel(access == .restricted
            ? "系统限制了触控中心的蓝牙访问，无法扫描。请检查「隐私与安全性 → 蓝牙」中的限制。"
            : "触控中心没有蓝牙权限，尚未开始扫描。请在「隐私与安全性 → 蓝牙」中允许访问，再点「查找原装笔」。")
        needsBluetoothAccess = true
    }

    private func deadline(_ seconds: Int, _ text: String? = nil) {
        timeout?.cancel()
        let task = DispatchWorkItem { [weak self] in
            guard let self else { return }
            if let text { self.cancel(text) }
            else if !self.candidates.isEmpty { self.cancel("选择超时，请重新查找。") }
            else if self.sawSleepingPen {
                self.cancel("发现了笔的广播，但笔未开放连接。请取下再吸回，并确认未连接其他设备。")
            }
            else if let explanation = PenDiscoveryTally.radio()?.noCandidates(since: self.tally.initial) {
                self.cancel(explanation)
            }
            else if self.sawAdvertisement {
                self.cancel("收到蓝牙广播，未识别到联想笔。请用笔尖点「查找原装笔」，再靠近屏幕几秒。")
            } else {
                self.cancel("未收到低功耗蓝牙广播。请检查蓝牙和笔座后重试。")
            }
        }
        timeout = task
        DispatchQueue.main.asyncAfter(deadline: .now() + .seconds(seconds), execute: task)
    }

    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        guard central === manager else { return }
        switch central.state {
        case .poweredOn:
            guard target == nil, !scanning else { return }
            guard CBManager.authorization == .allowedAlways else {
                explainBluetoothAccess(CBManager.authorization)
                return
            }
            // A bonded pen may already be attached to the macOS HID host
            // and no longer advertise. Only re-use a single existing model.
            // This path never starts a scan or claims a dock address match.
            let connected = central.retrieveConnectedPeripherals(
                withServices: [hidID, infoID, batteryID] + TBPenHint.services)
            if tally.fromDock {
                guard stillDocked else { return cancel("笔已取下，已停止吸附查找。") }
                switch TBPenBAS.select(connected.map { $0.name }) {
                case .one(let index) where TBPenModel.named(connected[index].name) == .pro:
                    tally.fromSystem = true
                    dockReader = nil
                    beginConnection(Candidate(peripheral: connected[index], hint: .named(.pro), rssi: nil))
                    return
                case .multiple:
                    return cancel("系统已连接多支联想笔，请手动选择。")
                default: break
                }
            }
            tally.initial = PenDiscoveryTally.radio()
            if tally.fromDock && (!stillDocked || tally.initial?.supportsDockCheck != true) {
                return cancel("无法核对笔座地址，请取下笔后手动查找。")
            }
            if !pairingRequested {
                pairingRequested = OPDTelemetryBridge.setPenPairing(true)
            }
            if tally.fromDock {
                guard pairingRequested else { return cancel("笔控制器未接受吸附查找，请手动查找。") }
                message = "正在核对吸附笔的蓝牙广播，请保持吸附。"
            } else {
                message = pairingRequested ? "正在查找，请让笔尖靠近屏幕几秒。" :
                    "笔控制器未接受查找请求，正在通过系统蓝牙查找。"
            }
            scanning = true
            tally.save("search")
            deadline(30)
            // An already connected pen may no longer advertise. Never
            // offer an anonymous device on the strength of generic HID.
            if !tally.fromDock {
                for pen in connected {
                    if let hint = TBPenHint.find(local: nil, cached: pen.name, services: []) {
                        offer(pen, hint: hint, rssi: nil)
                    }
                }
            }
            // The local name can arrive later than the first advertising
            // packet. Deduplicate in offer(), not in the Bluetooth stack.
            central.scanForPeripherals(withServices: nil,
                options: [CBCentralManagerScanOptionAllowDuplicatesKey: true])
        case .unknown: break
        case .unauthorized: explainBluetoothAccess(CBManager.authorization)
        case .poweredOff: cancel("请先开启系统蓝牙。")
        default: cancel("蓝牙暂不可用，请在系统设置中检查。")
        }
    }

    func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                        advertisementData: [String: Any], rssi RSSI: NSNumber) {
        guard central === manager, scanning, target == nil else { return }
        if !sawAdvertisement {
            sawAdvertisement = true
            if candidates.isEmpty && !tally.fromDock { message = "已收到附近的蓝牙广播。让笔尖靠近屏幕，等待手写笔出现。" }
        }
        let services = advertisementData[CBAdvertisementDataServiceUUIDsKey] as? [CBUUID] ?? []
        let solicited = advertisementData[CBAdvertisementDataSolicitedServiceUUIDsKey] as? [CBUUID] ?? []
        let overflow = advertisementData[CBAdvertisementDataOverflowServiceUUIDsKey] as? [CBUUID] ?? []
        let data = advertisementData[CBAdvertisementDataServiceDataKey] as? [CBUUID: Data] ?? [:]
        let local = advertisementData[CBAdvertisementDataLocalNameKey] as? String
        let id = peripheral.identifier
        let packet = TBPenHint.find(local: local, cached: peripheral.name,
                                    services: services + overflow + solicited + Array(data.keys))
        if let packet, hints[id]?.model == nil || packet.model != nil { hints[id] = packet }
        let isConnectable = (advertisementData[CBAdvertisementDataIsConnectable] as? NSNumber)?.boolValue
        tally.observe(local, cached: peripheral.name, services: services + overflow + solicited + Array(data.keys),
                      strength: RSSI.intValue, canConnect: isConnectable, hint: packet)
        if tally.fromDock {
            // A cached name, a retrieved link, a solicited service or an
            // advertisement for an unrelated HID cannot start a dock link.
            guard local == TBPenModel.pro.name, isConnectable == true,
                  services.contains(hidID), let packet, packet.model == .pro else { return }
            considerDock(Candidate(peripheral: peripheral, hint: packet, rssi: RSSI.intValue))
            return
        }
        guard let hint = hints[id] else { return }
        guard isConnectable != false else {
            if candidates.isEmpty && !sawSleepingPen {
                sawSleepingPen = true
                message = "已发现笔的广播，等待笔允许连接。请检查它是否连到了其他设备。"
            }
            return
        }
        offer(peripheral, hint: hint, rssi: RSSI.intValue)
    }

    private func offer(_ peripheral: CBPeripheral, hint: TBPenHint, rssi: Int?) {
        let candidate = Candidate(peripheral: peripheral, hint: hint, rssi: rssi)
        if let index = candidates.firstIndex(where: { $0.id == candidate.id }) {
            if candidates[index].hint == .service && hint.model != nil { candidates[index] = candidate }
        } else {
            candidates.append(candidate)
            tally.candidates = candidates.count
            tally.save("candidate")
            let snapshot = PenDiscoveryTally.radio()
            if let start = tally.initial?.tipMatched, let now = snapshot?.tipMatched, now > start {
                message = "已收到与笔尖地址一致的广播。请选择自己的笔，连接后会核对型号。"
            } else if let start = tally.initial?.matched, let now = snapshot?.matched, now > start {
                message = "已收到与笔座地址一致的广播。请选择自己的笔，连接后会核对型号。"
            } else {
                message = "请选择自己的笔。连接后会核对型号。"
            }
        }
    }

    private func considerDock(_ next: Candidate) {
        if let current = dockCandidate {
            if next.id != current.id { cancel("附近有多支同名笔，已停止吸附连接。请手动选择。") }
            return
        }
        guard next.peripheral.state == .disconnected else {
            return cancel("系统已有蓝牙连接，请手动核对这支笔。")
        }
        dockCandidate = next
        tally.candidates = 1
        tally.save("candidate")
        dockTask = Task { @MainActor [weak self] in
            // Let one HCI batch and the CoreBluetooth callbacks settle.
            do { try await Task.sleep(for: .milliseconds(500)) } catch { return }
            guard !Task.isCancelled, let self, self.awaitingDock, self.scanning,
                  let match = self.dockCandidate else { return }
            self.dockTask = nil
            guard self.stillDocked, match.peripheral.state == .disconnected,
                  let snapshot = PenDiscoveryTally.radio(),
                  snapshot.onlyDockReports(since: self.tally.initial) else {
                return self.cancel("本轮广播与笔座地址无法唯一对应，请取下笔后手动查找。")
            }
            self.linkStart = snapshot
            self.beginConnection(match)
        }
    }

    func connect(_ pen: Candidate) {
        guard !tally.fromDock, let selected = candidates.first(where: { $0.id == pen.id }) else { return }
        beginConnection(selected)
    }

    private func beginConnection(_ selected: Candidate) {
        guard let manager, manager.state == .poweredOn, scanning || tally.fromSystem, target == nil else { return }
        scanning = false
        if manager.isScanning { manager.stopScan() }
        // Keep NT36532 mode 2 alive through LE connection establishment.
        // The touch worker still imposes its own 30 second upper bound.
        candidates = []
        hints.removeAll()
        expected = selected.hint.model
        target = selected.peripheral
        // Delegate callbacks are only accepted after the dock link check.
        tally.save("connecting")
        message = tally.fromSystem ? "正在核对系统已连接的手写笔。" :
            "正在连接 \(selected.name)。若系统弹出配对请求，请核对并确认。"
        deadline(60, "连接或配对超时。请在系统蓝牙设置中核对。")
        manager.connect(selected.peripheral, options: nil)
    }

    func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        guard central === manager, peripheral === target, active else { return }
        if tally.fromDock && !tally.fromSystem {
            // A CoreBluetooth UUID does not contain the public peer address.
            // Require the driver's fresh, successful central-side completion
            // before any service discovery. Never infer a match from a name.
            dockTask = Task { @MainActor [weak self] in
                for retry in 0...4 {
                    if retry > 0 {
                        do { try await Task.sleep(for: .milliseconds(50)) } catch { return }
                    }
                    guard !Task.isCancelled, let self, self.awaitingDock,
                          let peer = self.target, peer.state == .connected else { return }
                    if self.stillDocked, PenDiscoveryTally.radio()?.oneDockLink(since: self.linkStart) == true {
                        self.dockTask = nil
                        self.dockCandidate = nil
                        self.linkStart = nil
                        self.dockReader = nil
                        self.inspectServices(peer)
                        return
                    }
                }
                if !Task.isCancelled { self?.cancel("未核实本次连接与笔座地址一致，已断开。请手动查找。") }
            }
        } else { inspectServices(peripheral) }
    }

    private func inspectServices(_ peripheral: CBPeripheral) {
        endPairingMode()
        peripheral.delegate = self
        tally.save("services")
        message = "蓝牙已连接，正在检查手写笔服务。"
        peripheral.discoverServices([infoID, hidID])
    }

    func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral,
                        error: Error?) {
        guard central === manager, peripheral === target else { return }
        cancel("无法连接手写笔，请在系统蓝牙设置中检查。")
    }

    func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral,
                        error: Error?) {
        guard central === manager, peripheral === target else { return }
        cancel("手写笔已断开。")
    }

    func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        guard peripheral === target else { return }
        if verified != nil { TBPenBattery.shared.discovered(peripheral, error: error); return }
        guard active else { return }
        guard error == nil else { return systemPairing() }
        hid = peripheral.services?.first { $0.uuid == hidID }
        let services = peripheral.services?.filter { $0.uuid == infoID } ?? []
        if services.count == 1, let info = services.first {
            peripheral.discoverCharacteristics([pnpID], for: info)
        } else {
            systemPairing()
        }
    }

    private func checkHID(_ peripheral: CBPeripheral) {
        // macOS may reserve HID services for the system Bluetooth stack.
        guard identified != nil, let hid else { return systemPairing() }
        peripheral.discoverCharacteristics([reportMap], for: hid)
    }

    func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService,
                    error: Error?) {
        guard peripheral === target else { return }
        if verified != nil { TBPenBattery.shared.characteristics(peripheral, service, error: error); return }
        guard active else { return }
        let info = service.uuid == infoID
        guard info || (service === hid && identified != nil) else { return }
        let uuid = info ? pnpID : reportMap
        let fields = service.characteristics?.filter { $0.uuid == uuid } ?? []
        guard error == nil, fields.count == 1, let field = fields.first,
              field.properties.contains(.read) else {
            return systemPairing()
        }
        // Reading an encryption-required HID report map lets macOS initiate
        // pairing. There is no write of a PIN or vendor-specific command.
        if !info { message = "请留意系统配对提示，只确认自己的手写笔。" }
        peripheral.readValue(for: field)
    }

    func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic,
                    error: Error?) {
        guard peripheral === target else { return }
        if verified != nil { TBPenBattery.shared.received(peripheral, characteristic, error: error); return }
        guard active else { return }
        guard error == nil, let data = characteristic.value, !data.isEmpty else {
            return systemPairing()
        }
        if characteristic.uuid == pnpID {
            guard let model = TBPenModel.verified(data, expected: expected) else {
                tally.save("model-mismatch")
                return cancel("设备标识与联想笔型号不符，已断开。")
            }
            identified = model
            checkHID(peripheral)
        } else if characteristic.uuid == reportMap, let identified {
            finish(identified, "已读取手写笔服务。配对是否已保存，请以系统蓝牙设置为准。")
        }
    }

    private func systemPairing() {
        guard let identified else {
            tally.save("no-model")
            return cancel("无法核实这支笔的设备标识，已断开。请在系统蓝牙设置中核对。")
        }
        finish(identified, "应用无法确认系统配对。请打开蓝牙设置，选择这支笔完成配对。")
    }

    private func finish(_ model: TBPenModel, _ detail: String) {
        timeout?.cancel()
        timeout = nil
        guard let target, target.state == .connected else { return cancel("手写笔已断开。") }
        verified = model
        tally.save("verified", model: model)
        TBPenBattery.shared.selectVerified(target, model: model)
        refreshProfile()
        message = "\(model.name) 已连接。\(detail)"
        active = false
    }

    func peripheral(_ peripheral: CBPeripheral, didModifyServices invalidatedServices: [CBService]) {
        if peripheral === target && invalidatedServices.contains(where: { $0.uuid == infoID || $0.uuid == hidID }) {
            cancel("手写笔服务已变更，请重新查找。")
        } else if peripheral === target && verified != nil {
            TBPenBattery.shared.invalidated(peripheral, invalidatedServices)
        }
    }
}

struct LenovoPenPairingView: View {
    let enabled: Bool
    let status: TBPenStatus
    @Binding var autoConnect: Bool
    @ObservedObject var connection: LenovoPenConnection
    @ObservedObject private var reader = TBPenBattery.shared

    var body: some View {
        Section("蓝牙连接") {
            Toggle("吸附时查找并连接 Tab Pen Pro", isOn: $autoConnect)
                .disabled(!enabled)
            if enabled && autoConnect {
                Text("每次吸附只查找一次。请保持吸附至连接成功，如系统提示配对，请核对后确认。")
                    .font(.caption).foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            }
            if let model = connection.verified ?? reader.verified, enabled {
                Label(model.name + " · 已核对型号", systemImage: "checkmark.circle.fill")
                    .foregroundStyle(.green)
            } else if enabled, let hint = status.dockPeerHint, !connection.active {
                Label(hint, systemImage: "pencil.tip").font(.callout)
            } else if enabled && status.dock.mask.map({ $0 > 0 }) == true {
                Label("已吸附，蓝牙型号尚未核实", systemImage: "pencil.tip")
                    .font(.callout)
            }
            HStack {
                if connection.verified != nil {
                    Button("结束本次连接") { connection.cancel() }
                } else if connection.active {
                    Button("取消") { connection.cancel() }
                } else if reader.verified == nil {
                    Button("查找原装笔") { connection.search() }
                        .disabled(!enabled)
                }
                Button("打开系统蓝牙设置") {
                    if let url = URL(string: "x-apple.systempreferences:com.apple.BluetoothSettings") {
                        NSWorkspace.shared.open(url)
                    }
                }
            }
            ForEach(connection.candidates) { candidate in
                Button("连接 \(candidate.name)（\(candidate.detail)）") {
                    connection.connect(candidate)
                }
                .disabled(!enabled)
            }
            Text(!enabled ? "请先打开上方的“手写笔”开关。" :
                 (reader.verified != nil && connection.verified == nil && !connection.active
                    ? "已识别系统连接的联想笔。" : connection.message))
                .font(.caption)
                .foregroundStyle(.secondary)
            if enabled && connection.scanning && connection.candidates.isEmpty, let progress = status.discovery {
                Text(progress).font(.caption).foregroundStyle(.secondary)
            }
            if enabled && connection.needsBluetoothAccess {
                Button("打开蓝牙隐私设置") {
                    if let url = URL(string: "x-apple.systempreferences:com.apple.settings.PrivacySecurity.extension?Privacy_Bluetooth") {
                        NSWorkspace.shared.open(url)
                    }
                }
            }
        }
        .onChange(of: enabled) { _, on in
            if !on { connection.cancel() }
        }
        .onDisappear { connection.panelClosed() }
    }
}
