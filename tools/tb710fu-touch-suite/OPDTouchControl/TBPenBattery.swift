// SPDX-License-Identifier: BSD-2-Clause-Patent
// Model names and the legacy charging byte are based on the TB710FU Android
// PenController.java (sungwon1002/android_device_lenovo_TB710FU@c7417afe).
import Combine
import CoreBluetooth
import Foundation

// Factory 1.5.04.470 BleGattHelper reads the two little-endian IDs in
// the seven-byte PnP value. BtPenModels checks both against the Lenovo table.
// A name or a service UUID alone is only a discovery hint.
enum TBPenModel: UInt16, CaseIterable {
    case pro = 0x61a1, pro2 = 0x622e, plus = 0x617f, precision3 = 0x612b

    var name: String {
        switch self {
        case .pro: "Lenovo Tab Pen Pro"
        case .pro2: "Lenovo Tab Pen Pro 2"
        case .plus: "Lenovo Tab Pen Plus"
        case .precision3: "Lenovo Precision Pen 3"
        }
    }

    static func named(_ text: String?) -> Self? {
        guard let text else { return nil }
        let key = text.split(whereSeparator: \.isWhitespace).joined(separator: " ").lowercased()
        return allCases.first { $0.name.lowercased() == key }
    }

    static func advertised(_ local: String?, cached: String?) -> Self? {
        named(local) ?? named(cached)
    }

    static func verified(_ data: Data?, expected: Self?) -> Self? {
        guard let data, data.count == 7 else { return nil }
        let bytes = Array(data)
        // The original Tab Pen Pro exposes source 1 on this tablet. Keep
        // accepting source 2, with the very same vendor and product checks.
        return verified(source: Int(bytes[0]), vendor: Int(bytes[1]) | Int(bytes[2]) << 8,
                        product: Int(bytes[3]) | Int(bytes[4]) << 8, expected: expected)
    }

    static func verified(source: Int, vendor: Int, product: Int, expected: Self?) -> Self? {
        guard source == 1 || source == 2, vendor == 0x17ef, let pid = UInt16(exactly: product),
              let model = Self(rawValue: pid), expected == nil || expected == model else { return nil }
        return model
    }
}

// A shortened local name may precede a scan response. It is never enough
// to authenticate a model or to start the automatic battery client.
enum TBPenHint: Equatable {
    case named(TBPenModel), service

    static let services = [CBUUID(string: "0000FE40-CC7A-482A-984A-7F2ED5B3E512"),
                           CBUUID(string: "00000000-000F-11E1-9AB4-0002A5D5C51B")]

    // Short names and board-local aliases are hints for the manual picker.
    // Do not infer a product, set the Pro profile or authorize a read from a name.
    static func plausible(_ text: String?) -> Bool {
        guard let key = text?.split(whereSeparator: \.isWhitespace).joined(separator: " ").lowercased()
        else { return false }
        return ["lenovo tab pen", "lenovo tab pen p", "lenovo tab pen pr", "lenovo tab pen pro2",
                "lenovo precision pen", "tab pen pro", "tab pen pro 2", "tab pen plus",
                "parker-v1", "parker", "picasso", "联想手写笔", "联想触控笔"].contains(key)
    }

    static func find(local: String?, cached: String?, services ids: [CBUUID]) -> Self? {
        if let model = TBPenModel.advertised(local, cached: cached) { return .named(model) }
        if ids.contains(where: services.contains) { return .service }
        if plausible(local) || plausible(cached) { return .service }
        return nil
    }

    var model: TBPenModel? {
        if case .named(let value) = self { return value }
        return nil
    }
}

// Keep the policy independent of CoreBluetooth objects. Nothing in this
// type starts Bluetooth, records an identifier, or reads the tablet battery.
enum TBPenBAS {
    enum Match: Equatable { case none, one(Int), multiple }
    static func select(_ names: [String?]) -> Match {
        var selected: Int?
        for index in names.indices where TBPenModel.named(names[index]) != nil {
            guard selected == nil else { return .multiple }
            selected = index
        }
        if let selected { return .one(selected) }
        return .none
    }

    static func level(_ data: Data?) -> Int? {
        guard let data, data.count == 1, let byte = data.first, byte <= 100 else { return nil }
        return Int(byte)
    }

    static func canNotify(_ properties: CBCharacteristicProperties) -> Bool {
        !properties.intersection([.notify, .indicate]).isEmpty &&
            properties.intersection([.notifyEncryptionRequired, .indicateEncryptionRequired]).isEmpty
    }

    static func usable(_ properties: CBCharacteristicProperties) -> Bool {
        properties.contains(.read) || canNotify(properties)
    }

    struct Status: Equatable {
        var percent: Int?
        var charging: Bool?
    }

    static func charging(_ data: Data?, legacy: Bool) -> Bool? {
        status(data, legacy: legacy)?.charging
    }

    static func status(_ data: Data?, legacy: Bool) -> Status? {
        guard let data else { return nil }
        // 2A1A is not the BAS 1.1 Battery Level Status. Only the exact
        // charging value is evidenced by the same-board Lenovo implementation.
        if legacy { return data.count == 1 && data.first == 0x30 ? Status(charging: true) : nil }

        // BAS 1.1 §3.2.1 / GSS Battery Level Status (2BED). Flags, a
        // little-endian Power State, then zero or more optional fields.
        guard (3...7).contains(data.count) else { return nil }
        let b = Array(data)
        let flags = b[0]
        let idBytes = flags & 1 == 0 ? 0 : 2
        let hasLevel = flags & 2 != 0
        let extraBytes = flags & 4 == 0 ? 0 : 1
        guard flags & 0xf8 == 0, b.count == 3 + idBytes + (hasLevel ? 1 : 0) + extraBytes,
              b[1] & 1 != 0, b[2] & 0x80 == 0,
              !hasLevel || b[3 + idBytes] <= 100 else { return nil }
        let charging: Bool?
        switch (b[1] >> 5) & 3 {
        case 1: charging = true
        case 2, 3: charging = false
        default: charging = nil
        }
        return Status(percent: hasLevel ? Int(b[3 + idBytes]) : nil, charging: charging)
    }
}

// Expire each field independently, including time spent asleep. Receiving
// a new percentage must never refresh an old charging indication.
struct TBPenReading<Value> {
    private var sample: (Value, ContinuousClock.Instant)?
    mutating func set(_ value: Value?, at now: ContinuousClock.Instant) {
        sample = value.map { ($0, now) }
    }
    mutating func current(at now: ContinuousClock.Instant) -> Value? {
        guard let (value, time) = sample, time <= now, now < time + .seconds(60) else {
            sample = nil
            return nil
        }
        return value
    }
}

// Read both forms of the BAS percentage. Do not carry any field or its
// timestamp across a change of peripheral. An unavailable field is not 0%.
struct TBPenLevels {
    private var direct = TBPenReading<Int>()
    private var inStatus = TBPenReading<Int>()
    mutating func update(_ n: Int?, status: Bool, at now: ContinuousClock.Instant) {
        let valid = n.flatMap { (0...100).contains($0) ? $0 : nil }
        if status { inStatus.set(valid, at: now) } else { direct.set(valid, at: now) }
    }
    mutating func current(at now: ContinuousClock.Instant) -> Int? {
        let a = direct.current(at: now)
        let b = inStatus.current(at: now)
        // Conflicting characteristic updates can arrive out of order.
        // Prefer the dedicated field until it expires.
        return a ?? b
    }
}

@MainActor
final class TBPenBattery: ObservableObject {
    static let shared = TBPenBattery()
    @Published private(set) var level: Int?
    @Published private(set) var charging: Bool?
    @Published private(set) var connected: Bool = false
    @Published private(set) var verified: TBPenModel?
    private weak var selected: CBPeripheral?
    private var selectedModel: TBPenModel?
    @Published private(set) var stateText: String = "未开启"
    private var session: TBPenSession?
    private var requested = false
    private var pairingActive = false

    private init() {}

    func start() {
        requested = true
        reconcileSession()
    }

    func stop() {
        requested = false
        reconcileSession()
    }

    // Pause while the pairing controller is looking for or verifying the pen.
    func setPairingActive(_ active: Bool) {
        pairingActive = active
        reconcileSession()
    }

    // A previous indication belongs to the previous attachment. Re-read only
    // when explicitly opted in and already holding a GATT connection.
    func dockChanged(attached: Bool) {
        session?.dockChanged(attached: attached)
    }

    // Use the user's verified link even if the advertising name was missing,
    // shortened, or different from the name returned after pairing.
    func selectVerified(_ peripheral: CBPeripheral?, model: TBPenModel?) {
        guard selected !== peripheral || selectedModel != model else { return }
        session?.stop()
        session = nil
        selected = peripheral
        selectedModel = model
        reconcileSession()
    }

    func discovered(_ peer: CBPeripheral, error: Error?) {
        if peer === selected { session?.peripheral(peer, didDiscoverServices: error) }
    }

    func characteristics(_ peer: CBPeripheral, _ service: CBService, error: Error?) {
        if peer === selected { session?.peripheral(peer, didDiscoverCharacteristicsFor: service, error: error) }
    }

    func received(_ peer: CBPeripheral, _ field: CBCharacteristic, error: Error?) {
        if peer === selected { session?.peripheral(peer, didUpdateValueFor: field, error: error) }
    }

    func invalidated(_ peer: CBPeripheral, _ services: [CBService]) {
        if peer === selected { session?.peripheral(peer, didModifyServices: services) }
    }

    private func reconcileSession() {
        guard requested, !pairingActive else {
            session?.stop()
            session = nil
            update(requested ? "配对期间暂不读取电量" : "未开启")
            return
        }
        guard session == nil else { return }
        update("正在检查蓝牙")
        let reader = TBPenSession()
        session = reader
        if let selected, let selectedModel {
            reader.adopt(self, peer: selected, model: selectedModel)
        } else {
            reader.start(self)
        }
    }

    fileprivate func update(_ text: String, model: TBPenModel? = nil, percent: Int? = nil, charge: Bool? = nil) {
        let linked = model != nil
        if verified != model { verified = model }
        if level != percent { level = percent }
        if charging != charge { charging = charge }
        if connected != linked { connected = linked }
        if stateText != text { stateText = text }
    }
}

// The manager and both delegates run on the main queue. Each opt-in owns
// a fresh session so a delayed callback cannot repopulate a stopped reader.
@MainActor
private final class TBPenSession: NSObject, @preconcurrency CBCentralManagerDelegate,
                                 @preconcurrency CBPeripheralDelegate {
    private let bas = CBUUID(string: "180F")
    private let info = CBUUID(string: "180A")
    private let productID = CBUUID(string: "2A50")
    private var identity: CBService?
    private var pnp: CBCharacteristic?
    private var model: TBPenModel?
    private var borrowed = false
    private var expected: TBPenModel?
    private let percent = CBUUID(string: "2A19")
    private let power = CBUUID(string: "2BED")
    private let legacy = CBUUID(string: "2A1A")
    private weak var owner: TBPenBattery?
    private var manager: CBCentralManager?
    private var pen: CBPeripheral?
    private var battery: CBService?
    private var levelChar: CBCharacteristic?
    private var chargeChar: CBCharacteristic?
    private var levels = TBPenLevels()
    private var charging = TBPenReading<Bool>()
    private var timer: Task<Void, Never>?
    private var deadline: ContinuousClock.Instant?
    private var nextRead: ContinuousClock.Instant?
    private var retryAfter: ContinuousClock.Instant?

    func dockChanged(attached: Bool) {
        charging = TBPenReading()
        guard let pen, pen.state == .connected, battery != nil else { return }
        publish()
        if attached && deadline == nil { readBattery(pen) }
    }

    func adopt(_ owner: TBPenBattery, peer: CBPeripheral, model: TBPenModel) {
        self.owner = owner
        self.borrowed = true
        self.model = model
        self.pen = peer
        guard peer.state == .connected else { owner.update("手写笔已断开"); return }
        discoverBattery(peer)
        startTimer()
    }

    func start(_ owner: TBPenBattery) {
        self.owner = owner
        manager = CBCentralManager(delegate: self, queue: .main,
                                   options: [CBCentralManagerOptionShowPowerAlertKey: false])
    }

    func stop() {
        owner = nil
        timer?.cancel()
        timer = nil
        manager?.delegate = nil
        releasePen()
        manager = nil
    }

    private func releasePen() {
        let prior = pen
        pen = nil
        if borrowed {
            // The pairing controller owns this peer. Do not replace its
            // delegate or disconnect it when the battery switch is turned off.
            if let prior, prior.state == .connected {
                for field in [levelChar, chargeChar].compactMap({ $0 }) where field.isNotifying {
                    prior.setNotifyValue(false, for: field)
                }
            }
        } else {
            prior?.delegate = nil
            if let prior, manager?.state == .poweredOn, prior.state != .disconnected {
                manager?.cancelPeripheralConnection(prior)
            }
        }
        clearBattery()
        identity = nil
        pnp = nil
        expected = nil
        model = nil
    }

    private func clearBattery() {
        battery = nil
        levelChar = nil
        chargeChar = nil
        levels = TBPenLevels()
        charging = TBPenReading()
        deadline = nil
        nextRead = nil
    }

    private func failed(_ text: String) {
        if model != nil, let pen, pen.state == .connected {
            clearBattery()
            retryAfter = ContinuousClock.now + .seconds(15)
            owner?.update(text, model: model)
            return
        }
        releasePen()
        retryAfter = ContinuousClock.now + .seconds(30)
        owner?.update(text)
    }

    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        guard central === manager else { return }
        timer?.cancel()
        timer = nil
        retryAfter = nil
        guard central.state == .poweredOn else {
            releasePen()
            switch central.state {
            case .unauthorized: owner?.update("未获蓝牙权限")
            case .poweredOff: owner?.update("蓝牙已关闭")
            case .unsupported: owner?.update("蓝牙不可用")
            default: owner?.update("正在检查蓝牙")
            }
            return
        }
        poll()
        startTimer()
    }

    private func startTimer() {
        timer?.cancel()
        timer = Task { @MainActor [weak self] in
            while !Task.isCancelled {
                do { try await Task.sleep(for: .seconds(5)) } catch { return }
                self?.poll()
            }
        }
    }

    private func selectedPen() -> CBPeripheral? {
        guard let manager, manager.state == .poweredOn else { return nil }
        let devices = manager.retrieveConnectedPeripherals(withServices: [bas, info, CBUUID(string: "1812")])
        let match = TBPenBAS.select(devices.map { $0.name })
        switch match {
        case .one(let index): return devices[index]
        case .none, .multiple:
            releasePen()
            retryAfter = nil
            if case .multiple = match { owner?.update("连接了多支联想笔") }
            else { owner?.update("未发现已连接的联想笔") }
            return nil
        }
    }

    // Recheck at asynchronous boundaries as well as at the periodic refresh.
    // A second pen may have appeared during discovery or before a read returns.
    private func current(_ peripheral: CBPeripheral) -> Bool {
        guard owner != nil, peripheral === pen, peripheral.state == .connected else { return false }
        if borrowed { return model != nil }
        guard let candidate = selectedPen() else { return false }
        guard candidate.identifier == peripheral.identifier else {
            releasePen()
            owner?.update("手写笔已变更")
            return false
        }
        return true
    }

    private func poll() {
        let now = ContinuousClock.now
        if borrowed {
            guard let pen, current(pen) else { owner?.update("手写笔已断开"); return }
            if let retryAfter {
                if now >= retryAfter { discoverBattery(pen) }
            } else if let deadline {
                if now >= deadline { failed("读取手写笔电池服务超时") }
            } else {
                if let nextRead, now >= nextRead { readBattery(pen) }
                publish()
            }
            return
        }
        guard let manager, let candidate = selectedPen() else { return }
        if let pen, pen.identifier != candidate.identifier { releasePen() }
        if pen == nil {
            if let retryAfter, now < retryAfter { return }
            // Apple requires a local GATT connection even for an existing
            // system connection. Never initiate one from a stored identifier.
            expected = TBPenModel.named(candidate.name)
            pen = candidate
            candidate.delegate = self
            deadline = now + .seconds(10)
            owner?.update("正在读取手写笔")
            retryAfter = nil
            manager.connect(candidate, options: nil)
            return
        }
        if let deadline {
            if now >= deadline { failed("读取手写笔超时") }
            return
        }
        guard let pen, pen.state == .connected else { failed("手写笔已断开"); return }
        if let retryAfter {
            if now >= retryAfter { discoverBattery(pen) }
            return
        }
        if let nextRead, now >= nextRead { readBattery(pen) }
        publish()
    }

    func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        guard central === manager, current(peripheral) else { return }
        owner?.update("系统蓝牙已连接，正在核对联想笔型号")
        peripheral.discoverServices([info])
    }

    func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        if central === manager && peripheral === pen { failed("无法读取手写笔") }
    }

    func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?) {
        if central === manager && peripheral === pen { failed("手写笔已断开") }
    }

    func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        guard current(peripheral), deadline != nil, retryAfter == nil else { return }
        if model == nil {
            let ids = peripheral.services?.filter { $0.uuid == info } ?? []
            guard !borrowed, error == nil, ids.count == 1, let identity = ids.first else {
                return failed("系统已连接，未能核对笔型号")
            }
            self.identity = identity
            peripheral.discoverCharacteristics([productID], for: identity)
            return
        }
        let services = peripheral.services?.filter { $0.uuid == bas } ?? []
        guard error == nil, services.count == 1, let service = services.first else {
            failed("无法确认手写笔电池"); return
        }
        battery = service
        peripheral.discoverCharacteristics([percent, power, legacy], for: service)
    }

    func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        guard current(peripheral), deadline != nil, retryAfter == nil else { return }
        if service === identity && model == nil && !borrowed {
            let ids = service.characteristics?.filter { $0.uuid == productID } ?? []
            guard error == nil, ids.count == 1, let field = ids.first, field.properties.contains(.read)
            else { return failed("系统已连接，无法读取笔型号") }
            pnp = field
            peripheral.readValue(for: field)
            return
        }
        guard service === battery, model != nil else { return }
        let chars = service.characteristics ?? []
        func unique(_ uuid: CBUUID) -> CBCharacteristic? {
            let matches = chars.filter { $0.uuid == uuid }
            guard matches.count == 1, let field = matches.first,
                  TBPenBAS.usable(field.properties) else { return nil }
            return field
        }
        guard error == nil else { failed("读取电池服务失败"); return }
        levelChar = unique(percent)
        chargeChar = unique(power) ?? unique(legacy)
        guard levelChar != nil || chargeChar != nil else {
            failed("手写笔未提供可用的电池信息"); return
        }
        deadline = nil
        // The Pro can deliver 2A1A independently of the 2A19 percentage.
        for field in [levelChar, chargeChar].compactMap({ $0 }) where TBPenBAS.canNotify(field.properties) {
            peripheral.setNotifyValue(true, for: field)
        }
        readBattery(peripheral)
    }

    private func discoverBattery(_ peripheral: CBPeripheral) {
        retryAfter = nil
        deadline = .now + .seconds(10)
        owner?.update("正在读取电量", model: model)
        peripheral.discoverServices([bas])
    }

    private func readBattery(_ peripheral: CBPeripheral) {
        nextRead = ContinuousClock.now + .seconds(30)
        if let levelChar, levelChar.properties.contains(.read) { peripheral.readValue(for: levelChar) }
        if let chargeChar, chargeChar.properties.contains(.read) { peripheral.readValue(for: chargeChar) }
    }

    func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic, error: Error?) {
        guard current(peripheral) else { return }
        let data = error == nil ? characteristic.value : nil
        if characteristic === pnp && !borrowed && model == nil {
            guard let expected, let verified = TBPenModel.verified(data, expected: expected) else {
                return failed("无法确认联想笔型号，未读取电量")
            }
            model = verified
            discoverBattery(peripheral)
            return
        }
        guard model != nil, deadline == nil, retryAfter == nil else { return }
        if characteristic === levelChar {
            levels.update(TBPenBAS.level(data), status: false, at: .now)
        } else if characteristic === chargeChar {
            let status = TBPenBAS.status(data, legacy: characteristic.uuid == legacy)
            levels.update(status?.percent, status: true, at: .now)
            charging.set(status?.charging, at: .now)
        } else { return }
        publish()
    }

    func peripheral(_ peripheral: CBPeripheral, didModifyServices invalidatedServices: [CBService]) {
        guard peripheral === pen else { return }
        if invalidatedServices.contains(where: { $0 === identity }) {
            model = nil
            failed("手写笔型号服务已变更")
        } else if invalidatedServices.contains(where: { $0 === battery }) {
            failed("手写笔电池服务已变更")
        }
    }

    private func publish() {
        let now = ContinuousClock.now
        let value = levels.current(at: now)
        let charge = charging.current(at: now)
        owner?.update(value == nil ? "已连接，等待电量" : "已连接", model: model,
                      percent: value, charge: charge)
    }
}
