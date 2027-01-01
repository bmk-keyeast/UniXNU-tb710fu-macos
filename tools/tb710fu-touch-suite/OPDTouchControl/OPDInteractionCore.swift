// SPDX-License-Identifier: BSD-2-Clause-Patent
// Pure, zero-AppKit geometry & interaction logic shared by:
//   - OPDRotationWindowAdapter (auto-adapt active resizable window after rotation)
//   - OPDFocusMonitor (double-tap focused input area to show virtual keyboard)
//   - Host-side Gate C unit tests (tests/interaction_core_swift_test.swift)

import CoreGraphics
import Foundation

// MARK: - Display Rotation & Coordinate Helpers

public func opdNormalizeRotationDeg(_ deg: Int) -> Int {
    let m = ((deg % 360) + 360) % 360
    switch m {
    case 45..<135:  return 90
    case 135..<225: return 180
    case 225..<315: return 270
    default:        return 0
    }
}

public func opdIsLandscapeRotation(_ deg: Int) -> Bool {
    opdNormalizeRotationDeg(deg) % 180 == 0
}

/// Converts a Quartz global top-left-origin rect to AppKit global bottom-left-origin coordinates.
/// `primaryScreenMaxY` is the height (`frame.maxY`) of the primary display (`NSScreen.screens.first`).
public func opdQuartzToAppKitRect(_ quartzRect: CGRect, primaryScreenMaxY: CGFloat) -> CGRect {
    guard !quartzRect.isNull else { return .zero }
    return CGRect(
        x: quartzRect.origin.x,
        y: primaryScreenMaxY - quartzRect.origin.y - quartzRect.size.height,
        width: quartzRect.size.width,
        height: quartzRect.size.height
    )
}

/// Converts an AppKit global bottom-left-origin rect to Quartz global top-left-origin coordinates.
public func opdAppKitToQuartzRect(_ appKitRect: CGRect, primaryScreenMaxY: CGFloat) -> CGRect {
    guard !appKitRect.isNull else { return .zero }
    return CGRect(
        x: appKitRect.origin.x,
        y: primaryScreenMaxY - appKitRect.origin.y - appKitRect.size.height,
        width: appKitRect.size.width,
        height: appKitRect.size.height
    )
}

/// Touch coordinates arrive top-down relative to the panel. AppKit positions
/// are global and can be negative when an external display is the main one.
public func opdTouchPosition(x: Double, y: Double, screen: CGRect) -> CGPoint {
    CGPoint(x: screen.minX + x * screen.width, y: screen.maxY - y * screen.height)
}

/// Preserve windows on an external monitor when the tablet rotates or when
/// the keyboard moves. Both rectangles must use the same AppKit coordinates.
public func opdShouldAdaptWindowOnBuiltinRotation(
    windowFrameAppKit: CGRect, builtinScreenFrame: CGRect
) -> Bool {
    guard !windowFrameAppKit.isEmpty, !builtinScreenFrame.isEmpty else { return false }
    let visible = windowFrameAppKit.intersection(builtinScreenFrame)
    guard !visible.isEmpty else { return false }
    let ratio = visible.width * visible.height / (windowFrameAppKit.width * windowFrameAppKit.height)
    if ratio != 0.5 { return ratio > 0.5 }
    return builtinScreenFrame.contains(CGPoint(x: windowFrameAppKit.midX, y: windowFrameAppKit.midY))
}

// MARK: - Active Window Rotation Adaptation

public func opdIsAdaptableWindow(
    role: String,
    subrole: String,
    isMinimized: Bool,
    isFullScreen: Bool,
    isSizeSettable: Bool
) -> Bool {
    guard isSizeSettable, !isMinimized, !isFullScreen else { return false }
    if !role.isEmpty && role != "AXWindow" { return false }
    if !subrole.isEmpty && subrole != "AXStandardWindow" { return false }
    return true
}

public func opdShouldTriggerRotationAdapt(
    oldDeg: Int,
    newDeg: Int,
    oldVisible: CGRect,
    newVisible: CGRect
) -> Bool {
    guard oldVisible.width >= 200, oldVisible.height >= 200,
          newVisible.width >= 200, newVisible.height >= 200 else {
        return false
    }
    return opdNormalizeRotationDeg(oldDeg) != opdNormalizeRotationDeg(newDeg)
}

/// Computes the adapted frame for a resizable window (in a uniform coordinate space such as AppKit)
/// when the display rotates from `oldVisible` to `newVisible`.
/// Returns `nil` if the window already matches the target within `2 pt` on every edge.
public func opdComputeAdaptedWindowFrame(
    current: CGRect,
    oldVisible: CGRect,
    newVisible: CGRect
) -> CGRect? {
    guard current.width >= 40, current.height >= 40,
          oldVisible.width >= 200, oldVisible.height >= 200,
          newVisible.width >= 200, newVisible.height >= 200 else {
        return nil
    }

    let sameDims = abs(oldVisible.width - newVisible.width) <= 4.0
        && abs(oldVisible.height - newVisible.height) <= 4.0

    let targetW: CGFloat
    let targetH: CGFloat
    let targetX: CGFloat
    let targetY: CGFloat

    if sameDims {
        // Same-orientation rotation (e.g. 90 <-> 270 or 0 <-> 180): keep frame unless out of bounds.
        let tol: CGFloat = 2.0
        let fits = current.minX >= newVisible.minX - tol
            && current.maxX <= newVisible.maxX + tol
            && current.minY >= newVisible.minY - tol
            && current.maxY <= newVisible.maxY + tol
        if fits { return nil }
        targetW = round(min(current.width, newVisible.width))
        targetH = round(min(current.height, newVisible.height))
        targetX = round(min(max(current.minX, newVisible.minX), newVisible.maxX - targetW))
        targetY = round(min(max(current.minY, newVisible.minY), newVisible.maxY - targetH))
    } else {
        let ratioW = min(max(current.width / oldVisible.width, 0.0), 1.5)
        let ratioH = min(max(current.height / oldVisible.height, 0.0), 1.5)
        let nearFullW = ratioW >= 0.90 || current.width >= oldVisible.width - 24.0
        let nearFullH = ratioH >= 0.86 || current.height >= oldVisible.height - 24.0
        let nearFullBoth = (ratioW >= 0.88 && ratioH >= 0.82)
            || (current.width >= oldVisible.width - 24.0 && current.height >= oldVisible.height - 24.0)

        if nearFullBoth {
            targetW = round(newVisible.width)
            targetH = round(newVisible.height)
            targetX = round(newVisible.minX)
            targetY = round(newVisible.minY)
        } else {
            let minW = min(newVisible.width, min(current.width, 360.0))
            let minH = min(newVisible.height, min(current.height, 320.0))

            if nearFullW {
                targetW = round(newVisible.width)
                let scaledH = round(newVisible.height * min(ratioH, 1.0))
                targetH = min(round(newVisible.height), max(scaledH, round(minH)))
            } else if nearFullH {
                targetH = round(newVisible.height)
                let scaledW = round(newVisible.width * min(ratioW, 1.0))
                targetW = min(round(newVisible.width), max(scaledW, round(minW)))
            } else {
                let scaledW = round(newVisible.width * min(ratioW, 1.0))
                let scaledH = round(newVisible.height * min(ratioH, 1.0))
                targetW = min(round(newVisible.width), max(scaledW, round(minW)))
                targetH = min(round(newVisible.height), max(scaledH, round(minH)))
            }

            let oldSlackX = oldVisible.width - current.width
            let oldSlackY = oldVisible.height - current.height
            let relX: CGFloat = oldSlackX > 1.0
                ? min(max((current.minX - oldVisible.minX) / oldSlackX, 0.0), 1.0)
                : 0.5
            let relY: CGFloat = oldSlackY > 1.0
                ? min(max((current.minY - oldVisible.minY) / oldSlackY, 0.0), 1.0)
                : 0.5

            let newSlackX = max(0.0, newVisible.width - targetW)
            let newSlackY = max(0.0, newVisible.height - targetH)
            targetX = round(min(max(newVisible.minX + relX * newSlackX, newVisible.minX), newVisible.maxX - targetW))
            targetY = round(min(max(newVisible.minY + relY * newSlackY, newVisible.minY), newVisible.maxY - targetH))
        }
    }

    let result = CGRect(x: targetX, y: targetY, width: targetW, height: targetH)
    if abs(result.minX - current.minX) < 2.0
        && abs(result.minY - current.minY) < 2.0
        && abs(result.width - current.width) < 2.0
        && abs(result.height - current.height) < 2.0 {
        return nil
    }
    return result
}

/// After attempting to resize a window, an app may enforce a larger `minSize` than requested.
/// Returns a clamped origin (keeping the top-left / visible portion on screen) if `actual`
/// overflows `targetVisible` by more than `2 pt`.
public func opdClampOriginAfterResize(actual: CGRect, targetVisible: CGRect) -> CGPoint? {
    guard actual.width >= 1, actual.height >= 1,
          targetVisible.width >= 1, targetVisible.height >= 1 else {
        return nil
    }
    let clampedX: CGFloat
    if actual.width >= targetVisible.width {
        clampedX = targetVisible.minX
    } else {
        clampedX = min(max(actual.minX, targetVisible.minX), targetVisible.maxX - actual.width)
    }

    let clampedY: CGFloat
    if actual.height >= targetVisible.height {
        // In AppKit coords, maxY is the top edge (title bar); keep top edge pinned at visible maxY.
        clampedY = targetVisible.maxY - actual.height
    } else {
        clampedY = min(max(actual.minY, targetVisible.minY), targetVisible.maxY - actual.height)
    }

    let rx = round(clampedX)
    let ry = round(clampedY)
    if abs(rx - actual.minX) < 2.0 && abs(ry - actual.minY) < 2.0 {
        return nil
    }
    return CGPoint(x: rx, y: ry)
}

// MARK: - Double-Tap Focused Input Detection

/// Detects double-taps from both native `clickCount >= 2` mouse events and touch-synthesized
/// rapid `clickCount == 1` leftMouseDown pairs (with finger jitter tolerance).
public struct OPDDoubleTapDetector {
    private var lastDownTime: Double = -1.0
    private var lastDownLocation: CGPoint = .zero

    public init() {}

    public mutating func reset() {
        lastDownTime = -1.0
        lastDownLocation = .zero
    }

    public mutating func recordMouseDown(
        timestamp: Double,
        location: CGPoint,
        clickCount: Int,
        maxInterval: Double = 0.45,
        maxDistance: CGFloat = 28.0
    ) -> Bool {
        if clickCount >= 2 {
            reset()
            return clickCount == 2
        }
        let dt = timestamp - lastDownTime
        let dist = hypot(location.x - lastDownLocation.x, location.y - lastDownLocation.y)
        if lastDownTime >= 0.0 && dt >= 0.02 && dt <= maxInterval && dist <= maxDistance {
            reset()
            return true
        }
        lastDownTime = timestamp
        lastDownLocation = location
        return false
    }
}

/// Checks whether a click point lies inside (or within `tolerance` of) the focused input element frame.
/// If the element reports an empty/unknown frame, returns `true` so custom inputs without AX geometry still work.
public func opdPointMatchesFocusedInput(
    clickPoint: CGPoint,
    focusedFrame: CGRect,
    tolerance: CGFloat = 16.0
) -> Bool {
    if focusedFrame.isNull || focusedFrame.isEmpty || focusedFrame.width <= 1.0 || focusedFrame.height <= 1.0 {
        return true
    }
    return focusedFrame.insetBy(dx: -tolerance, dy: -tolerance).contains(clickPoint)
}

// The route is selected once per proximity session. A request and the
// active path may legitimately differ until the pen leaves the display.
struct TBPenRoute: Equatable {
    let requested: Bool
    let active: Bool
    let inRange: Bool
    let down: UInt32
    let up: UInt32

    init?(_ fields: [Substring: Substring]) {
        func bit(_ key: Substring) -> Bool? {
            switch fields[key] {
            case "0": return false
            case "1": return true
            default: return nil
            }
        }
        guard let request = bit("pointer_requested"), let current = bit("pointer_active"),
              let near = bit("in_range"), let downs = UInt32(fields["pointer_down"] ?? ""),
              let ups = UInt32(fields["pointer_up"] ?? "") else { return nil }
        requested = request
        active = current
        inRange = near
        down = downs
        up = ups
    }

    var status: String {
        let next = requested ? "桌面指针" : "原生笔"
        guard inRange else { return "下次靠近 · \(next)" }
        let current = active ? "桌面指针" : "原生笔"
        return active == requested ? "当前 · \(current)" : "当前\(current)，移开后切换到\(next)"
    }

    // Copy only in response to an explicit tap. No shell, administrator
    // prompt or privileged process runs from the application.
    var command: String {
        requested ? "sudo /usr/sbin/sysctl -w kern.tb710fu_pen_pointer=0" :
                    "sudo /usr/sbin/sysctl -w kern.tb710fu_pen_pointer=1"
    }
}

// A magnet, a transmitter and a charging receiver are three different
// observations. Only the last one can supply an affirmative charge state.
enum TBPenCharge: Equatable {
    case unknown, charging, idle, full, limit, hot, cold, misplaced, stopped

    var label: String {
        switch self {
        case .unknown: "充电状态未知"
        case .charging: "正在充电"
        case .idle: "未在充电"
        case .full: "已充满"
        // The charger can clear cps_level at the 100% cutoff. Report the reason,
        // without inventing a fresh percentage or a full-charge flag.
        case .limit: "笔座上次报告 100%，已停充"
        case .hot: "温度过高，已停充"
        case .cold: "温度过低，已停充"
        case .misplaced: "请重新对准笔座"
        case .stopped: "笔座已停充"
        }
    }

    var fault: Bool { [.hot, .cold, .misplaced, .stopped].contains(self) }
}

struct TBPenDock: Equatable {
    var mask: Int?
    var settling = false
    var level: Int?
    var state = TBPenCharge.unknown
    var allowBluetooth = false

    init(_ fields: [Substring: Substring]) {
        guard let age = Int(fields["hall_age_ms"] ?? ""), (0...500).contains(age),
              let raw = Int(fields["hall_mask"] ?? ""), (0...3).contains(raw) else { return }
        // Older kernels only report Hall. They never supply CPS readings.
        guard let activity = fields["dock"] else {
            mask = raw
            allowBluetooth = raw > 0
            return
        }
        guard fields["enabled"] == "1" else { return }
        if activity == "1", raw == 0 { mask = 0; return }
        guard raw > 0 else { return }
        let phase = fields["dock_phase"]
        if activity == "0" && phase == "waiting" { settling = true; return }
        guard activity == "2" || activity == "3" else { return }
        mask = raw
        if phase == "stopped" {
            switch fields["dock_reason"] {
            case "dock-fault": state = .misplaced
            case "hot": state = .hot
            case "cold": state = .cold
            case "limit": state = .limit
            default: state = .stopped
            }
        } else if phase == "on" {
            allowBluetooth = true
        } else { return }
        guard let sampleAge = Int(fields["cps_age_ms"] ?? ""), (0..<30000).contains(sampleAge),
              let percent = Int(fields["cps_level"] ?? ""), (0...100).contains(percent) else { return }
        if phase == "stopped" {
            guard fields["dock_reason"] == "full", fields["charging"] == "full" else { return }
            state = .full
        } else {
            switch fields["charging"] {
            case "yes": state = .charging
            case "no": state = .idle
            case "unknown": break
            default: return
            }
        }
        level = percent
    }
}

// Hall measures proximity. The tablet's PenService uses the touch-panel
// level for Bluetooth pen models and a different low flag for capacitive pens.
struct TBPenStatus: Equatable {
    let hasHall: Bool
    let dock: TBPenDock
    var mask: Int? { dock.mask }
    let tipDown: UInt32?
    let tipUp: UInt32?
    let strokes: String?
    let route: TBPenRoute?
    let enabled: Bool
    let inRange: Bool
    let penType: Int
    let samples: UInt32?
    let ageMs: Int
    let nvtLevel: Int?
    let discovery: String?
    let proProfile: String?
    let manualProfile: Bool?
    let pressurePath: String?
    let dockPeerHint: String?
    let dockPeerPresent: Bool
    // Hall alone is insufficient. An address packet and a subsequent
    // charge packet are independent of the magnet and of the Bluetooth name.
    var dockReady: Bool { dockPeerPresent && (dock.level != nil || dock.state == .limit) }

    var supportsPercent: Bool { [1, 2, 3, 5, 6].contains(penType) }

    init(_ line: String = "") {
        var fields: [Substring: Substring] = [:]
        for token in line.split(whereSeparator: { $0.isWhitespace }) {
            let pair = token.split(separator: "=", maxSplits: 1, omittingEmptySubsequences: false)
            if pair.count == 2 { fields[pair[0]] = pair[1] }
        }
        enabled = fields["enabled"] == "1"
        manualProfile = fields["pro_manual"].flatMap { $0 == "1" ? true : ($0 == "0" ? false : nil) }
        if let spi = fields["spi_peak"].flatMap({ UInt16($0) }),
           let hid = fields["hid_peak"].flatMap({ UInt16($0) }), spi <= 8191, hid <= 8191 {
            pressurePath = "开机峰值   SPI \(spi)   ·   HID \(hid)"
        } else { pressurePath = nil }
        if enabled && (fields["pro_link"] == "1" || manualProfile == true) {
            switch fields["pro_ack"] {
            case "1": proProfile = "控制器已响应 Pro 请求，请实测峰值"
            case "0": proProfile = "控制器未确认 Pro 压感模式"
            default: proProfile = "正在确认 Pro 压感模式"
            }
        } else { proProfile = nil }
        if enabled && fields["command"] == "2" {
            if fields["pending"] == "1" { discovery = "正在请求笔控制器开启配对…" }
            else if fields["pending"] == "0", fields["ack"] == "1", fields["rc"] == "0" {
                let tip = fields["tip_peer"] == "1" && fields["hall_mask"] == "0"
                discovery = tip ? "笔尖已上报地址，正在核对蓝牙广播。" : "笔控制器已确认配对模式。"
            } else { discovery = "笔控制器未确认配对模式，请取下后重新吸附。" }
        } else { discovery = nil }
        inRange = fields["in_range"] == "1"
        route = TBPenRoute(fields)
        penType = Int(fields["pen_type"] ?? "-1") ?? -2
        samples = UInt32(fields["samples"] ?? "")
        ageMs = Int(fields["age_ms"] ?? "") ?? -1
        if enabled, inRange, fields["battery_source"] == "nvt", (0..<40).contains(ageMs),
           let value = Int(fields["battery"] ?? ""), (1...100).contains(value) {
            nvtLevel = value
        } else {
            nvtLevel = nil
        }
        hasHall = fields["hall_mask"] != nil
        dock = TBPenDock(fields)
        dockPeerPresent = enabled && (dock.mask ?? 0) > 0 && fields["dock_peer"] == "1"
        if dockPeerPresent {
            dockPeerHint = "笔座已读到蓝牙地址。可吸附连接，或取下后用笔尖查找。"
        } else if enabled && dock.mask == 0 && fields["dock_peer"] == "2" {
            dockPeerHint = "可按刚取下的笔的地址查找。"
        } else { dockPeerHint = nil }
        tipDown = UInt32(fields["tip_down"] ?? "")
        tipUp = UInt32(fields["tip_up"] ?? "")
        if let down = tipDown, let up = tipUp,
           let light = UInt32(fields["light_down"] ?? "") {
            strokes = "落笔 \(down) · 抬笔 \(up) · 首帧低压 \(light)"
        } else {
            strokes = nil
        }
    }

    var position: String {
        if dock.settling { return "正在检测磁吸" }
        switch mask {
        case 0: return "未吸附"
        // OOS7 HALL_DOCKED is true when either active-low sensor is near.
        // A single asserted channel is normal. It says nothing about charging.
        case 1, 2, 3: return "已吸附"
        default: return "磁吸状态未知"
        }
    }
}

// Compare real driver contacts with events delivered to the local test area.
// Keep the two sources separate. Never infer a double-click from timing.
struct TBPenTestCounts: Equatable {
    private var startDown: UInt32?
    private var startUp: UInt32?
    private(set) var clicks = 0
    private(set) var doubles = 0
    private(set) var peak: Int?
    private(set) var quartzPeak: Int?
    private(set) var pointEvents = 0
    private(set) var pressed = false

    mutating func begin(_ status: TBPenStatus) {
        guard startDown == nil, let down = status.tipDown, let up = status.tipUp else { return }
        startDown = down
        startUp = up
    }

    func contacts(_ status: TBPenStatus) -> String {
        guard let d = status.tipDown, let u = status.tipUp, let startDown, let startUp,
              d >= startDown, u >= startUp else { return "—" }
        return "\(d - startDown) / \(u - startUp)"
    }

    mutating func down(_ count: Int, pressure: Float?) {
        clicks += 1
        if count == 2 { doubles += 1 }
        pressed = true
        peak = nil
        quartzPeak = nil
        pointEvents = 0
        moved(pressure)
    }

    // Preserve separate event fields. Device pressure is measured elsewhere.
    mutating func point(_ pressure: Float, quartz: Double?, standalone: Bool) {
        guard pressed else { return }
        if standalone { pointEvents += 1 }
        moved(pressure)
        if let quartz, (0...1).contains(quartz) {
            quartzPeak = max(quartzPeak ?? 0, Int((quartz * 100).rounded()))
        }
    }

    mutating func moved(_ pressure: Float?) {
        guard pressed, let pressure, (0...1).contains(pressure) else { return }
        peak = max(peak ?? 0, Int((pressure * 100).rounded()))
    }

    mutating func up() { pressed = false }
}

// Consume one opportunity per confirmed attachment. Loss of a sample,
// cancellation, a radio timeout or a sleep/wake cycle must never re-arm it.
struct TBPenDockTrigger {
    private var consumed = false

    mutating func begin(_ status: TBPenStatus, allowed: Bool) -> Bool {
        if !allowed || status.mask == 0 { consumed = false; return false }
        guard status.dockReady, !consumed else { return false }
        consumed = true
        return true
    }
}

// Anonymous WCN7850 counters. Only compare snapshots within one search.
// An advertisement is never proof of the actual connection or pen model.
struct TBPenScanProgress {
    let mode: Int
    let reports: UInt32
    let extended: UInt32
    let pen: UInt32
    let starts: UInt32
    let errors: UInt32
    let matched: UInt32?
    let other: UInt32?
    let linked: UInt32?
    let tipMatched: UInt32?
    let tipOther: UInt32?
    let tipLinked: UInt32?

    init?(_ line: String) {
        var fields: [Substring: Substring] = [:]
        for token in line.split(whereSeparator: { $0.isWhitespace }) {
            let pair = token.split(separator: "=", maxSplits: 1)
            guard pair.count == 2, fields[pair[0]] == nil else { return nil }
            fields[pair[0]] = pair[1]
        }
        guard let mode = Int(fields["mode"] ?? ""), (0...3).contains(mode),
              let reports = UInt32(fields["reports"] ?? ""),
              let extended = UInt32(fields["extended"] ?? ""),
              let pen = UInt32(fields["pen"] ?? ""), pen <= extended, extended <= reports,
              let starts = UInt32(fields["starts"] ?? ""),
              let errors = UInt32(fields["errors"] ?? "") else { return nil }
        self.mode = mode
        self.reports = reports
        self.extended = extended
        self.pen = pen
        self.starts = starts
        self.errors = errors
        matched = fields["dock_match"].flatMap { UInt32($0) }
        other = fields["dock_other"].flatMap { UInt32($0) }
        linked = fields["dock_link"].flatMap { UInt32($0) }
        tipMatched = fields["tip_match"].flatMap { UInt32($0) }
        tipOther = fields["tip_other"].flatMap { UInt32($0) }
        tipLinked = fields["tip_link"].flatMap { UInt32($0) }
    }

    var supportsDockCheck: Bool {
        matched != nil && other != nil && linked != nil && mode != 1 && mode != 2
    }

    // An old match, an intervening reset, another Pro or a concurrent link
    // disqualifies this search. Keep the manual path available in all cases.
    func onlyDockReports(since before: Self?) -> Bool {
        guard let before, before.supportsDockCheck, mode == 3, supportsDockCheck,
              starts >= before.starts, reports >= before.reports, extended >= before.extended,
              errors == before.errors, other == before.other, linked == before.linked,
              tipMatched == before.tipMatched, tipOther == before.tipOther, tipLinked == before.tipLinked,
              let matched, let old = before.matched, matched > old, pen > before.pen else { return false }
        return pen - before.pen == matched - old &&
            extended - before.extended >= pen - before.pen && reports - before.reports >= extended - before.extended
    }

    func oneDockLink(since before: Self?) -> Bool {
        guard let before, mode == 3, before.mode == 3, before.supportsDockCheck,
              let linked, let old = before.linked, linked > old, linked - old == 1,
              let matched, let earlier = before.matched, matched >= earlier, pen >= before.pen,
              reports >= before.reports, extended >= before.extended, starts >= before.starts,
              errors == before.errors, other == before.other,
              tipMatched == before.tipMatched, tipOther == before.tipOther, tipLinked == before.tipLinked
              else { return false }
        return pen - before.pen == matched - earlier
    }

    func noCandidates(since before: Self?) -> String? {
        guard let before, reports >= before.reports, extended >= before.extended,
              pen >= before.pen, errors >= before.errors, starts >= before.starts else { return nil }
        if mode == 1 {
            return "当前使用传统蓝牙扫描，无法发现仅发送扩展广播的笔。"
        }
        guard mode == 3 else { return nil }
        if pen > before.pen {
            if let tipMatched, let old = before.tipMatched, tipMatched > old {
                return "已收到与笔尖地址一致的广播，系统尚未列出可连接的笔。请查看系统蓝牙设置。"
            }
            if let matched, let old = before.matched, matched > old {
                return "已收到与笔座地址一致的广播，系统尚未列出可连接的笔。请查看系统蓝牙设置。"
            }
            return "蓝牙驱动收到了 Tab Pen Pro 广播，系统尚未列出可连接的笔。请查看系统蓝牙设置。"
        }
        if let tipOther, let old = before.tipOther, tipOther > old {
            return "发现同名笔，但地址与当前笔尖不符。请只用自己的笔点「查找原装笔」。"
        }
        if let other, let old = before.other, other > old {
            return "发现同名笔，但地址与笔座记录不符。请将自己的笔重新吸附，再取下查找。"
        }
        if extended > before.extended {
            return "已收到扩展广播，未识别到这支笔。请用笔尖点「查找原装笔」，再靠近屏幕几秒。"
        }
        if errors > before.errors && starts == before.starts && reports == before.reports {
            return "本次蓝牙扫描未收到报告，驱动记录了请求错误。请稍后重试。"
        }
        return nil
    }
}

struct TBPenNVT {
    struct Reading {
        let level: Int
        let type: Int
        let at: ContinuousClock.Instant
        var historical = false
        var source: String { type == -1 ? "触控估计" : "笔上报" }
    }

    private var previous = TBPenStatus()
    private var confirmed: Reading?
    private var candidate: Reading?
    private var docked = false

    // A new in-range session may belong to another pen of the same model.
    // Retain the last level across the short gap from leaving the surface
    // until docking. Never use this cache for a charging indication.
    mutating func observe(_ status: TBPenStatus, at now: ContinuousClock.Instant) {
        defer {
            previous = status
            if let mask = status.mask { docked = mask > 0 }
        }
        guard status.enabled, status.penType == -1 || status.supportsPercent else {
            confirmed = nil
            candidate = nil
            return
        }
        let detached = docked && status.mask == 0
        let restarted = (status.samples ?? UInt32.max) < (previous.samples ?? 0)
        if detached || restarted || (status.inRange && !previous.inRange) ||
            (status.penType != -1 && status.penType != previous.penType) {
            confirmed = nil
            candidate = nil
        }
        if let old = confirmed, now < old.at || now >= old.at + .seconds(120) { confirmed = nil }
        guard status.inRange else {
            candidate = nil
            return
        }
        guard let level = status.nvtLevel else {
            confirmed = nil
            candidate = nil
            return
        }
        if status.samples != nil, status.samples == previous.samples,
           status.penType == previous.penType, level == previous.nvtLevel { return }
        let next = Reading(level: level, type: status.penType, at: now - .milliseconds(status.ageMs))
        if status.supportsPercent {
            candidate = nil
            confirmed = next
            return
        }
        // Older builds may not identify the pen. A flag of 1 could mean
        // low battery on a capacitive pen. Re-reading one packet is not evidence.
        guard level >= 2, status.samples != nil else {
            candidate = nil
            confirmed = nil
            return
        }
        if let prior = candidate, prior.level == level,
           next.at >= prior.at, next.at < prior.at + .seconds(3) {
            confirmed = next
        } else {
            confirmed = nil
        }
        candidate = next
    }

    // An off-screen sample must never impersonate a current reading.
    // Use it for display only, and only after a confirmed departure.
    func forDisplay(at now: ContinuousClock.Instant) -> Reading? {
        if let live = current(at: now) { return live }
        guard !previous.inRange, previous.mask == 0,
              var value = confirmed, value.at <= now, now < value.at + .seconds(120)
        else { return nil }
        value.historical = true
        return value
    }

    func current(at now: ContinuousClock.Instant) -> Reading? {
        guard var value = confirmed, value.at <= now, now < value.at + .seconds(120) else { return nil }
        if previous.inRange && now < value.at + .seconds(2) { return value }
        guard (previous.mask ?? 0) > 0 else { return nil }
        value.historical = true
        return value
    }
}

struct TBPenPower {
    let level: Int?
    let state: TBPenCharge
    var charging: Bool? { state == .unknown ? nil : state == .charging }
    let source: String?
    let historical: Bool

    init(enabled: Bool, connected: Bool, level: Int?, charging: Bool?, mask: Int?,
         nvt: TBPenNVT.Reading? = nil, dock: TBPenDock? = nil) {
        let valid = enabled && connected
        let ble: Int? = valid ? level.flatMap { (0...100).contains($0) ? $0 : nil } : nil
        let attached = (mask ?? 0) > 0
        let cps = attached ? dock?.level : nil
        // A cutoff is a recorded event on this attachment, not a live
        // level. Prefer it to an older off-screen writing estimate, never
        // to a fresh CPS, verified BLE, or in-range pen measurement.
        let cutoff = attached && dock?.state == .limit && cps == nil && ble == nil &&
            nvt?.historical != false
        self.level = cutoff ? nil : (cps ?? ble ?? nvt?.level)
        source = cutoff || cps != nil ? "笔座" : (ble != nil ? "蓝牙" : nvt?.source)
        historical = cutoff || (cps == nil && ble == nil && nvt?.historical == true)
        if attached, let dock, dock.state != .unknown {
            state = dock.state
        } else if attached, valid, dock?.allowBluetooth != false, let charging {
            state = charging ? .charging : .idle
        } else { state = .unknown }
    }

    var stateText: String {
        state == .limit ? "已停充" : state.label
    }

    var detail: String? {
        if historical && state == .limit && level == nil { return "上次 100% · 笔座" }
        guard let level, let source else { return nil }
        return (historical ? "上次 " : "") + "\(level)% · \(source)"
    }

    var summary: String {
        let value = historical ? (detail ?? "电量未知") : (level.map { "\($0)%" } ?? "电量未知")
        return state == .unknown ? value : "\(value) · \(stateText)"
    }
}

struct TBPenNotice {
    private var previous: Int?
    private var previousState = TBPenCharge.unknown
    private var awaitingLevelUntil: ContinuousClock.Instant?

    // Establish a silent baseline on launch, wake, re-enable and after a stale
    // sample. The kernel has already debounced both sides of the attachment.
    mutating func update(mask: Int?, charging: Bool?, hasLevel: Bool = false,
                         state: TBPenCharge = .unknown,
                         now: ContinuousClock.Instant = ContinuousClock.now) -> String? {
        let next: TBPenCharge = charging == true ? .charging : state
        defer {
            self.previous = mask
            if next != .unknown || (mask ?? 0) == 0 { previousState = next }
        }
        guard let previous, let mask else {
            awaitingLevelUntil = nil
            return nil
        }
        let edge = (previous == 0) != (mask == 0)
        if edge {
            awaitingLevelUntil = hasLevel ? nil : now + .seconds(8)
            if mask == 0 { return "已取下手写笔" }
        }
        let late = hasLevel && awaitingLevelUntil.map { now < $0 } == true
        if hasLevel { awaitingLevelUntil = nil }
        if mask > 0 && (edge || previousState != next) {
            // Expiry of the last full-charge packet is not a new fault.
            if !edge && previousState == .full && next == .stopped { return nil }
            if next == .charging { return "手写笔正在充电" }
            if next == .full { return "手写笔已充满" }
            if next.fault || next == .limit { return "手写笔充电已暂停" }
            if edge { return "手写笔已吸附" }
            if next == .idle { return "手写笔未在充电" }
        }
        return late ? "手写笔电量" : nil
    }
}

struct TBPenBanner: Equatable {
    let title: String
    let subtitle: String
    let attached: Bool
    let level: Int?
    let state: TBPenCharge

    init(_ event: String, attached: Bool, power: TBPenPower, previous: String? = nil) {
        self.attached = attached
        state = attached ? power.state : .unknown
        level = power.historical ? nil : power.level
        // The charging card has one line alongside the ring. Keep the
        // cause, percentage and source, and state the stop only once.
        title = state == .limit || state.fault ? "手写笔已停充" : event
        if !attached {
            subtitle = previous ?? "可以开始书写"
        } else if state == .limit {
            subtitle = level == nil ? "上次 100% · 笔座" : (power.source ?? "蓝牙") + "电量"
        } else if state.fault {
            switch state {
            case .hot: subtitle = "温度过高"
            case .cold: subtitle = "温度过低"
            case .misplaced: subtitle = state.label
            default: subtitle = "请检查笔座"
            }
        } else if power.historical, let detail = power.detail {
            subtitle = detail
        } else if state == .unknown {
            subtitle = "等待充电状态"
        } else if let source = power.source {
            subtitle = source + "电量"
        } else {
            subtitle = "已吸附 · 电量未知"
        }
    }
}

// MARK: - Lock transition scheduling

// Startup, a native lock notification and the secure-input watcher can all ask
// for the same status. Only an active request from the current lock cycle may
// schedule a redirect. A plain cache warm-up never requests a session switch.
struct OPDLockStatusQuery {
    private var generation: UInt64 = 0
    private var inFlight = false
    private var redirectSource: String?

    mutating func request(redirectFrom source: String?) -> UInt64? {
        if let source { redirectSource = source }
        guard !inFlight else { return nil }
        inFlight = true
        generation &+= 1
        return generation
    }

    mutating func cancel() {
        inFlight = false
        redirectSource = nil
    }

    mutating func finish(_ token: UInt64) -> String? {
        guard inFlight, token == generation else { return nil }
        defer { cancel() }
        return redirectSource
    }
}

// Presentation only. A configured loginwindow preference by itself does
// not indicate whether the one-shot cold boot path was available or ran.
struct OPDLoginStatus: Equatable {
    var system: Bool?
    var boot: Bool?
    var used: Bool?

    enum ColdBoot { case unknown, inactive, configured, completed }

    var coldBoot: ColdBoot {
        if used == true { return .completed }
        if system == false || boot == false { return .inactive }
        guard system == true, boot == true, used == false else { return .unknown }
        return .configured
    }
}

// A switch to loginwindow while powerd parks the display can cancel sleep.
// Only a matching system resume plus a visible panel ends this hold.
struct OPDSleepLockCycle {
    private var announced: TimeInterval?
    private var eligible = false
    private var displayWake = false
    private var nativeRequested = false
    private(set) var resumed = false
    private(set) var generation: UInt64 = 0
    enum Decision: Equatable { case ignore, wait, locked, lock, finish }
    static func immediate(_ value: Any?) -> Bool? {
        guard let n = value as? NSNumber, CFGetTypeID(n) == CFNumberGetTypeID(),
              ["s", "i", "l", "q", "S", "I", "L", "Q"].contains(String(cString: n.objCType)),
              (0...Int64(Int32.max)).contains(n.int64Value) else { return nil }
        return n.int64Value == 0
    }

    func holdsSwitch(now: TimeInterval) -> Bool {
        guard let start = announced else { return false }
        return now >= start && now - start < 60
    }

    mutating func announce(now: TimeInterval, eligible: Bool) -> Bool {
        guard !holdsSwitch(now: now) || resumed else { return false }
        generation &+= 1
        self.eligible = eligible
        nativeRequested = false
        resumed = false
        displayWake = false
        announced = now
        return true
    }

    mutating func systemWake(now: TimeInterval) -> UInt64? {
        guard holdsSwitch(now: now), !resumed else { return nil }
        resumed = true
        return generation
    }

    mutating func displayChanged(lit: Bool) { displayWake = lit }

    // Lock the existing session as soon as a real resume is in progress.
    // A native lock can be requested under the system curtain. Switching
    // consoles there can strand it. A dark wake alone must not light the LCD.
    mutating func takeNativeRequest(_ ticket: UInt64, now: TimeInterval, panelLit: Bool?,
                                    owner: Bool, locked: Bool, immediate: Bool?, switching: Bool) -> Bool {
        guard ticket == generation, resumed, holdsSwitch(now: now), !nativeRequested,
              eligible, (panelLit ?? displayWake), owner, !locked, immediate == true,
              !switching else { return false }
        nativeRequested = true
        return true
    }

    mutating func decide(_ ticket: UInt64, now: TimeInterval, panelLit: Bool?, visible: Bool,
                         owner: Bool, locked: Bool, immediate: Bool?, switching: Bool,
                         settled: Bool) -> Decision {
        guard ticket == generation, resumed, holdsSwitch(now: now) else { return .ignore }
        // The LCD may still be physically dark while CG reports an active screen.
        guard (panelLit ?? displayWake), visible else { return .wait }
        // loginwindow can briefly report a lock which disappears on full wake.
        // Never redirect that transient lock. A visible unlocked session with
        // an explicit immediate requirement can be locked straight away.
        if locked && !settled { return .wait }
        defer { end() }
        guard owner, !switching else { return .finish }
        if locked { return .locked }
        return eligible && !nativeRequested && immediate == true ? .lock : .finish
    }

    mutating func end() {
        announced = nil
        eligible = false
        resumed = false
        displayWake = false
        generation &+= 1
    }
}

enum OPDLockWakeAction: Equatable {
    case cancel, redirect
    case retry(after: TimeInterval)

    static func decide(attempt: Int, onConsole: Bool?, locked: Bool, obscured: Bool) -> Self {
        if onConsole == false { return .cancel }
        let confirmed = onConsole == true && locked
        if confirmed && !obscured { return .redirect }
        // The first lock flag can lag a wake event. Allow it ~200 ms to
        // settle, and a confirmed lock up to 2 s for the curtain to clear.
        guard attempt >= 0, attempt < (confirmed ? 16 : 4) else { return .cancel }
        switch attempt {
        case 0: return .retry(after: 0.016)
        case 1: return .retry(after: 0.032)
        case 2: return .retry(after: 0.064)
        case 3: return .retry(after: 0.096)
        default: return .retry(after: 0.150)
        }
    }
}

func opdCanAdjustFocusedWindow(active: pid_t, focused: pid_t, own: pid_t) -> Bool {
    active > 0 && active == focused && focused != own
}
