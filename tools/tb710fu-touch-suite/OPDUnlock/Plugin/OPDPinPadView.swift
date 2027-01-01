// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPDPinPadView — Fullscreen 1:1 Dark Clear Liquid Glass PIN, Pattern & Native Password
// Unlock UI for Lenovo TB710FU (2000x3200).
//
// Visual spec aligned with OPDLiquidGlassUI.swift (Boot #117):
//   - NSAppearance(named: .darkAqua) + .glassEffect(.clear.tint(.black.opacity(0.18)).interactive())
//   - Zero Emoji, 100% native macOS SF Symbols
//   - Adaptive HiDPI controls with a reserved action bar and compact-size fallback
//   - Zero-latency Touch Down digit input + auto-verify on pinLength
//   - One-handed bias (center / left / right), 120 Hz spring shake, live cooldown timer
//   - Built-in Native Password + Touch QWERTY fallback (zero external keyboard required)

import Accelerate
import AppKit
import Combine
import ImageIO
import SwiftUI

enum OPDUnlockMode: String {
    case pin
    case pattern
    case nativePassword
}

struct OPDUnlockStatusModel: Decodable {
    var ok = false
    var vaultPresent = false
    var username: String = ""
    var pinEnabled: Bool = false
    var pinLength: Int = 4
    var patternEnabled: Bool = false
    var defaultMode: String = "pin"
    var handedness: String = "center"
    var hidePattern: Bool = false
    var failCount: Int = 0
    var cooldownRemaining: Int = 0
    var triesUntilNextLock: Int = 5
    var forceNativePassword: Bool = false
    var vaultCorrupt: Bool = false

    private struct NameHint: Decodable { let username: String }

    static func parse(json: String) -> Self {
        // Both daemon versions supply the complete status. A framed reply
        // can still be an error object or lack the current attempt limits.
        let decoder = JSONDecoder()
        let data = Data(json.utf8)
        if !data.contains(0), let status = try? decoder.decode(Self.self, from: data),
           status.ok, (4...8).contains(status.pinLength),
           status.failCount >= 0, status.cooldownRemaining >= 0, status.triesUntilNextLock >= 0,
           !(status.pinEnabled || status.patternEnabled)
               || (status.vaultPresent && !status.vaultCorrupt && !status.username.isEmpty) {
            return status
        }
        // The existing transport fallback includes a name for the editable
        // system login form. Do not infer enabled pads from a partial reply.
        var fallback = Self()
        fallback.username = (try? decoder.decode(NameHint.self, from: data).username) ?? ""
        fallback.forceNativePassword = true
        fallback.vaultCorrupt = true
        return fallback
    }
}

// MARK: - Native wallpaper backdrop

// Only immutable system wallpaper candidates are shared. Serialize first use
// off the main actor and keep at most one decoded thumbnail. A missing image
// can be retried, and memory pressure may evict the cached CGImage.
private actor SystemBackdrop {
    static let shared = SystemBackdrop()
    private let cache = NSCache<NSString, CGImage>()

    func image(load: @Sendable () -> CGImage?) -> CGImage? {
        if let hit = cache.object(forKey: "wallpaper") { return hit }
        guard let decoded = load() else { return nil }
        cache.setObject(decoded, forKey: "wallpaper", cost: decoded.bytesPerRow * decoded.height)
        return decoded
    }
}

private func loadLockscreenBackdrop(_ candidates: [String] = [
        "/System/Library/Desktop Pictures/.wallpapers/Sonoma Horizon/Sonoma Horizon.heic",
        "/System/Library/Desktop Pictures/Sonoma.heic",
        "/System/Library/Desktop Pictures/Mac Blue.heic",
        "/System/Library/Desktop Pictures/Radial Sky Blue.heic",
    ]) -> CGImage? {
    for path in candidates {
        let url = URL(fileURLWithPath: path)
        guard let src = CGImageSourceCreateWithURL(url as CFURL, nil) else { continue }
        let opts: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageIfAbsent: true,
            kCGImageSourceCreateThumbnailWithTransform: true,
            kCGImageSourceThumbnailMaxPixelSize: 320,
            kCGImageSourceShouldCacheImmediately: true,
        ]
        if let cg = CGImageSourceCreateThumbnailAtIndex(src, 0, opts as CFDictionary) {
            return cg
        }
    }
    return nil
}

// MARK: - 120 Hz interaction path

// Filter the small immutable thumbnail once, away from AppKit. Three 5x5 box
// passes approximate a 12 pt blur at 1600 pt. Never blur a full-screen layer
// during unlock, a pad switch, or a drag. Keep the gradient on allocation failure.
func filteredLockBackdrop(_ image: CGImage) -> CGImage? {
    let w = image.width, h = image.height
    guard w >= 5, h >= 5, max(w, h) <= 320 else { return nil }
    let space = CGColorSpaceCreateDeviceRGB()
    func bitmap() -> CGContext? {
        CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                  space: space, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)
    }
    guard let src = bitmap(), let dst = bitmap(), let a = src.data, let b = dst.data else { return nil }
    src.draw(image, in: CGRect(x: 0, y: 0, width: w, height: h))
    return withExtendedLifetime((src, dst)) {
        var from = vImage_Buffer(data: a, height: UInt(h), width: UInt(w), rowBytes: src.bytesPerRow)
        var to = vImage_Buffer(data: b, height: UInt(h), width: UInt(w), rowBytes: dst.bytesPerRow)
        for _ in 0..<3 {
            guard vImageBoxConvolve_ARGB8888(&from, &to, nil, 0, 0, 5, 5, nil,
                                             vImage_Flags(kvImageEdgeExtend)) == kvImageNoError else { return nil }
            swap(&from, &to)
        }
        return dst.makeImage()
    }
}

private struct OPDLockBackdrop: View {
    @State private var image: CGImage?

    var body: some View {
        GeometryReader { geo in
            if let image {
                Image(decorative: image, scale: 1)
                    .resizable()
                    .aspectRatio(contentMode: .fill)
                    .frame(width: geo.size.width, height: geo.size.height)
                    .clipped()
                    .overlay(Color.black.opacity(0.34))
            } else {
                LinearGradient(
                    colors: [Color(red: 0.06, green: 0.09, blue: 0.16), Color(red: 0.02, green: 0.03, blue: 0.07)],
                    startPoint: .topLeading,
                    endPoint: .bottomTrailing
                )
            }
        }
        .allowsHitTesting(false)
        .task(priority: .utility) {
            guard image == nil else { return }
            let decoded = await SystemBackdrop.shared.image {
                guard !Task.isCancelled, let thumbnail = loadLockscreenBackdrop() else { return nil }
                return filteredLockBackdrop(thumbnail)
            }
            if !Task.isCancelled { image = decoded }
        }
    }
}

// MARK: - Spring Shake Modifier

struct OPDShakeEffect: GeometryEffect {
    var animatableData: CGFloat

    func effectValue(size: CGSize) -> ProjectionTransform {
        let dx = sin(animatableData * .pi * 6.0) * 14.0 * (1.0 - min(animatableData, 1.0) * 0.25)
        return ProjectionTransform(CGAffineTransform(translationX: dx, y: 0))
    }
}

// MARK: - Compact Liquid Glass Touch QWERTY Keyboard for Pre-Login Native Password Fallback

struct OPDLockTouchKeyboard: View {
    @Binding var text: String
    let onSubmit: () -> Void

    @State private var shifted = false
    @State private var symbols = false
    @State private var moreSymbols = false

    private let rowsLower = [
        ["q","w","e","r","t","y","u","i","o","p"],
        ["a","s","d","f","g","h","j","k","l"],
        ["z","x","c","v","b","n","m"],
    ]
    private let rowsSymbols = [
        ["1","2","3","4","5","6","7","8","9","0"],
        ["-","/",":",";","(",")","$","&","@","\""],
        [".",",","?","!","'","_","#","%","*","+"],
    ]
    private let rowsMoreSymbols = [
        ["[","]","{","}","#","%","^","*","+","="],
        ["_","\\","|","~","<",">","`","€","£","¥"],
        [".",",","?","!","'","\"","@","$","&","/"],
    ]

    var body: some View {
        VStack(spacing: 8) {
            let activeRows = symbols ? (moreSymbols ? rowsMoreSymbols : rowsSymbols) : rowsLower
            ForEach(0..<activeRows.count, id: \.self) { r in
                HStack(spacing: 6) {
                    if r == 2 && !symbols {
                        keyButton(symbol: shifted ? "shift.fill" : "shift", width: 54, active: shifted) {
                            shifted.toggle()
                        }
                    } else if r == 2 && symbols {
                        keyButton(label: moreSymbols ? "123" : "#+=", width: 54, active: moreSymbols) {
                            moreSymbols.toggle()
                        }
                    }
                    ForEach(Array(activeRows[r].enumerated()), id: \.offset) { _, ch in
                        let display = (!symbols && shifted) ? ch.uppercased() : ch
                        keyButton(label: display, width: nil, active: false) {
                            text.append(display)
                            if shifted { shifted = false }
                        }
                    }
                    if r == 2 {
                        keyButton(symbol: "delete.left", width: 54, active: false) {
                            if !text.isEmpty { text.removeLast() }
                        }
                    }
                }
            }
            HStack(spacing: 8) {
                keyButton(label: symbols ? "ABC" : "123", width: 76, active: symbols) {
                    symbols.toggle()
                    if !symbols { moreSymbols = false }
                }
                keyButton(label: "空格", width: nil, active: false) {
                    text.append(" ")
                }
                keyButton(symbol: "return", width: 92, active: true) {
                    onSubmit()
                }
            }
        }
        .padding(12)
        .opdLockMaterial(RoundedRectangle(cornerRadius: 22, style: .continuous), tint: .black.opacity(0.22))
    }

    @ViewBuilder
    private func keyButton(label: String? = nil,
                           symbol: String? = nil,
                           width: CGFloat?,
                           active: Bool,
                           action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Group {
                if let sym = symbol {
                    Image(systemName: sym)
                        .font(.system(size: 16, weight: .semibold))
                } else if let lbl = label {
                    Text(lbl)
                        .font(.system(size: 17, weight: .medium, design: .rounded))
                }
            }
            .foregroundStyle(.white)
            .frame(maxWidth: width == nil ? .infinity : width, minHeight: 44, maxHeight: 44)
            .background(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .fill(active ? Color.accentColor.opacity(0.55) : Color.white.opacity(0.14))
            )
            .contentShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
        }
        .buttonStyle(.plain)
        .focusEffectDisabled()
    }
}

// MARK: - Main Fullscreen Liquid Glass Unlock View

struct OPDUnlockRootView: View {
    let initialStatus: OPDUnlockStatusModel
    let onVerifyPin: (String, @escaping (Bool, String?, UInt32, UInt32, UInt32, Bool) -> Void) -> Void
    let onVerifyPattern: (String, @escaping (Bool, String?, UInt32, UInt32, UInt32, Bool) -> Void) -> Void
    let onVerifyNative: (String, String, @escaping (Bool, String?, UInt32, UInt32, UInt32, Bool) -> Void) -> Void
    let onUpdatePrefs: (String, String, Bool) -> Void
    let onFetchStatus: (@escaping (String) -> Void) -> Void

    @State private var status: OPDUnlockStatusModel
    @State private var mode: OPDUnlockMode
    @State private var handedness: OPDHandedness
    @State private var hidePattern: Bool

    @State private var enteredPin: String = ""
    @State private var nativeUsername: String = ""
    @State private var nativePassword: String = ""
    @State private var editingUsername: Bool = false
    @State private var isVerifying: Bool = false
    @State private var isUnlocked: Bool = false
    @State private var isErrorState: Bool = false
    @State private var shakeTrigger: CGFloat = 0
    @State private var bannerMessage: String = ""
    @State private var cooldownSec: Int = 0
    @State private var forceNative: Bool = false


    init(initialStatus: OPDUnlockStatusModel,
         onVerifyPin: @escaping (String, @escaping (Bool, String?, UInt32, UInt32, UInt32, Bool) -> Void) -> Void,
         onVerifyPattern: @escaping (String, @escaping (Bool, String?, UInt32, UInt32, UInt32, Bool) -> Void) -> Void,
         onVerifyNative: @escaping (String, String, @escaping (Bool, String?, UInt32, UInt32, UInt32, Bool) -> Void) -> Void,
         onUpdatePrefs: @escaping (String, String, Bool) -> Void,
         onFetchStatus: @escaping (@escaping (String) -> Void) -> Void) {
        self.initialStatus = initialStatus
        self.onVerifyPin = onVerifyPin
        self.onVerifyPattern = onVerifyPattern
        self.onVerifyNative = onVerifyNative
        self.onUpdatePrefs = onUpdatePrefs
        self.onFetchStatus = onFetchStatus

        _status = State(initialValue: initialStatus)
        _nativeUsername = State(initialValue: initialStatus.username)
        _editingUsername = State(initialValue: initialStatus.username.isEmpty)
        _handedness = State(initialValue: OPDHandedness(rawValue: initialStatus.handedness) ?? .center)
        _hidePattern = State(initialValue: initialStatus.hidePattern)
        _cooldownSec = State(initialValue: initialStatus.cooldownRemaining)
        _forceNative = State(initialValue: initialStatus.forceNativePassword)

        let initMode: OPDUnlockMode
        var initBanner = ""
        if initialStatus.forceNativePassword || initialStatus.vaultCorrupt || (!initialStatus.pinEnabled && !initialStatus.patternEnabled) {
            initMode = .nativePassword
            if initialStatus.vaultCorrupt {
                initBanner = "保险库不可用，请使用系统密码登录"
            } else if initialStatus.forceNativePassword {
                initBanner = "错误次数过多，请使用系统密码登录以重置"
            }
        } else if initialStatus.defaultMode == "pattern" && initialStatus.patternEnabled {
            initMode = .pattern
        } else if initialStatus.pinEnabled {
            initMode = .pin
        } else {
            initMode = .pattern
        }
        _mode = State(initialValue: initMode)
        _bannerMessage = State(initialValue: initBanner)
    }

    private func clearPartialInput() {
        enteredPin = ""
        nativePassword = ""
    }

    private func triggerErrorShake(_ msg: String) {
        bannerMessage = msg
        isErrorState = true
        withAnimation(.linear(duration: 0.38)) {
            shakeTrigger += 1.0
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.55) {
            isErrorState = false
        }
    }

    private func handleDigit(_ d: String) {
        guard !isVerifying, !isUnlocked, cooldownSec <= 0, !forceNative else { return }
        guard enteredPin.count < status.pinLength else { return }
        enteredPin.append(d)
        if enteredPin.count == status.pinLength {
            submitPin(enteredPin)
        }
    }

    private func submitPin(_ pin: String) {
        isVerifying = true
        onVerifyPin(pin) { ok, errCode, failCnt, cdRem, triesLeft, forceNat in
            isVerifying = false
            if ok {
                isUnlocked = true
                bannerMessage = ""
                return
            }
            enteredPin = ""
            handleAuthFailure(errCode: errCode, failCnt: Int(failCnt), cdRem: Int(cdRem),
                              triesLeft: Int(triesLeft), forceNat: forceNat)
        }
    }

    private func submitPattern(_ nodes: [Int]) {
        guard !isVerifying, !isUnlocked, cooldownSec <= 0, !forceNative else { return }
        if nodes.count < 4 {
            triggerErrorShake("至少连接 4 个点")
            return
        }
        let patStr = nodes.map(String.init).joined(separator: "-")
        isVerifying = true
        onVerifyPattern(patStr) { ok, errCode, failCnt, cdRem, triesLeft, forceNat in
            isVerifying = false
            if ok {
                isUnlocked = true
                bannerMessage = ""
                return
            }
            handleAuthFailure(errCode: errCode, failCnt: Int(failCnt), cdRem: Int(cdRem),
                              triesLeft: Int(triesLeft), forceNat: forceNat)
        }
    }

    private func submitNativePassword() {
        let trimmedUser = nativeUsername.trimmingCharacters(in: .whitespacesAndNewlines)
        let targetUser = trimmedUser.isEmpty ? status.username : trimmedUser
        if targetUser.isEmpty {
            editingUsername = true
            triggerErrorShake("请先输入 macOS 用户名")
            return
        }
        guard !isVerifying, !nativePassword.isEmpty else { return }
        isVerifying = true
        let pw = nativePassword
        onVerifyNative(targetUser, pw) { ok, _, _, _, _, _ in
            isVerifying = false
            if ok {
                isUnlocked = true
                nativePassword = ""
                bannerMessage = ""
            } else {
                nativePassword = ""
                triggerErrorShake("系统密码错误，请重试")
            }
        }
    }

    private func handleAuthFailure(errCode: String?, failCnt: Int, cdRem: Int, triesLeft: Int, forceNat: Bool) {
        status.failCount = failCnt
        status.triesUntilNextLock = triesLeft
        if errCode == "system_password_changed" {
            forceNative = true
            mode = .nativePassword
            triggerErrorShake("系统密码已更新，请用系统密码登录并在 OPDTouchControl 重新同步")
            return
        }
        if errCode == "vault_corrupt" || errCode == "daemon_unreachable" {
            forceNative = true
            mode = .nativePassword
            triggerErrorShake("保险库异常，已自动切换至系统密码")
            return
        }
        if forceNat {
            forceNative = true
            mode = .nativePassword
            triggerErrorShake("错误次数过多，已强制切换至系统密码")
            return
        }
        if cdRem > 0 {
            cooldownSec = cdRem
            triggerErrorShake("已锁定，请 \(cdRem) 秒后重试")
            return
        }
        if triesLeft > 0 {
            triggerErrorShake("验证失败，还剩 \(triesLeft) 次机会")
        } else {
            triggerErrorShake("验证失败，请重试")
        }
    }

    var body: some View {
        GeometryReader { geo in
            let layout = OPDLockLayout(size: geo.size, hand: handedness, keyboard: mode == .nativePassword)

            ZStack {
                OPDLockBackdrop()

                OPDLockFace(layout: layout) {
                    OPDLockClock(compact: layout.twoColumns,
                                 caption: nativeUsername.isEmpty ? status.username : nativeUsername,
                                 symbol: isUnlocked ? "lock.open.fill" : "lock.fill")
                } pad: {
                    unlockCluster(layout: layout)
                        .id(geo.size)
                        .disabled(isVerifying || isUnlocked)
                } actions: {
                    bottomActionBar.disabled(isVerifying || isUnlocked)
                }
                .onChange(of: geo.size) { old, new in
                    if old.width != new.width || old.height != new.height { clearPartialInput() }
                }
            }
            .frame(width: geo.size.width, height: geo.size.height)
        }
        .ignoresSafeArea()
        .environment(\.opdLockStaticMaterial, true)
        .onChange(of: mode) { _, _ in clearPartialInput() }
        .onReceive(NSWorkspace.shared.notificationCenter.publisher(for: NSWorkspace.screensDidSleepNotification)) { _ in
            clearPartialInput()
        }
        .onDisappear { clearPartialInput() }
        // The service owns attempt limits. Only update countdown text while needed.
        .task(id: cooldownSec > 0) {
            while cooldownSec > 0 {
                do { try await Task.sleep(for: .seconds(1)) } catch { return }
                guard !Task.isCancelled, cooldownSec > 0 else { return }
                cooldownSec -= 1
                if cooldownSec == 0 { bannerMessage = "" }
            }
        }
    }

    @ViewBuilder
    private func unlockCluster(layout: OPDLockLayout) -> some View {
        VStack(spacing: 16) {
            // Status / Cooldown / Error Pill
            if !bannerMessage.isEmpty || cooldownSec > 0 {
                HStack(spacing: 7) {
                    Image(systemName: cooldownSec > 0 ? "clock.badge.exclamationmark" : "exclamationmark.triangle.fill")
                        .font(.system(size: 13, weight: .semibold))
                    Text(cooldownSec > 0 ? "已锁定，请 \(cooldownSec) 秒后重试" : bannerMessage)
                        .font(.system(size: 14, weight: .medium, design: .rounded))
                        .lineLimit(2)
                        .multilineTextAlignment(.center)
                }
                .foregroundStyle(.white)
                .padding(.horizontal, 16)
                .padding(.vertical, 8)
                .opdLockMaterial(Capsule(), tint: .red.opacity(0.32), base: .red.opacity(0.26))
                .transition(.opacity)
            }

            if isUnlocked {
                VStack(spacing: 14) {
                    Image(systemName: "lock.open.fill")
                        .font(.system(size: 36, weight: .semibold))
                        .foregroundStyle(.white)
                    ProgressView()
                        .controlSize(.regular)
                        .tint(.white)
                    Text("已解锁，正在进入桌面...")
                        .font(.system(size: 15, weight: .medium, design: .rounded))
                        .foregroundStyle(.white.opacity(0.92))
                }
                .padding(.horizontal, 28)
                .padding(.vertical, 24)
                .opdLockMaterial(RoundedRectangle(cornerRadius: 24, style: .continuous), tint: .black.opacity(0.18))
                .transition(.opacity.combined(with: .scale(scale: 0.96)))
            } else if mode == .pin {
                pinPadContent(btnDia: layout.diameter, keyGap: layout.gap)
            } else if mode == .pattern {
                patternContent(gridSz: layout.grid)
            } else {
                nativePasswordContent(cardW: layout.keyboardWidth)
            }
        }
        .modifier(OPDShakeEffect(animatableData: shakeTrigger))
    }

    @ViewBuilder
    private func pinPadContent(btnDia: CGFloat, keyGap: CGFloat) -> some View {
        VStack(spacing: 20) {
            // PIN dots
            HStack(spacing: 18) {
                ForEach(0..<status.pinLength, id: \.self) { i in
                    let filled = i < enteredPin.count
                    Circle()
                        .fill(
                            filled
                                ? (isErrorState ? Color.red : Color.white)
                                : Color.clear
                        )
                        .frame(width: 15, height: 15)
                        .overlay(
                            Circle().strokeBorder(
                                isErrorState ? Color.red.opacity(0.95) : Color.white.opacity(0.85),
                                lineWidth: 1.8
                            )
                        )
                        .scaleEffect(filled ? 1.15 : 1.0)
                        .animation(.spring(response: 0.14, dampingFraction: 0.7), value: filled)
                }
            }
            .padding(.bottom, 4)

            OPDPinSurface(diameter: btnDia, gap: keyGap,
                          disabled: isVerifying || cooldownSec > 0 || forceNative,
                          onDigit: { handleDigit($0) }) {
                if status.patternEnabled {
                    iconCircleKey(symbol: "point.3.connected.trianglepath.dotted", label: "手势解锁", diameter: btnDia) {
                        enteredPin = ""
                        mode = .pattern
                    }
                } else {
                    Color.clear.frame(width: btnDia, height: btnDia)
                }
            } trailing: {
                iconCircleKey(symbol: "delete.left", label: "退格", diameter: btnDia) {
                    if !enteredPin.isEmpty { enteredPin.removeLast() }
                }
                .opacity(enteredPin.isEmpty ? 0.45 : 1.0)
            }
        }
    }

    @ViewBuilder
    private func iconCircleKey(symbol: String, label: String, diameter: CGFloat, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Image(systemName: symbol)
                .font(.system(size: diameter * 0.28, weight: .semibold))
                .foregroundStyle(.white)
                .frame(width: diameter, height: diameter)
                .contentShape(Circle())
                .opdLockMaterial(Circle(), interactive: true)
                .overlay(Circle().strokeBorder(Color.white.opacity(0.18), lineWidth: 0.75))
        }
        .buttonStyle(.plain)
        .focusEffectDisabled()
        .accessibilityLabel(label)
    }

    @ViewBuilder
    private func patternContent(gridSz: CGFloat) -> some View {
        VStack(spacing: 14) {
            Text(hidePattern ? "绘制手势（隐私模式）" : "绘制手势解锁")
                .font(.system(size: 16, weight: .medium, design: .rounded))
                .foregroundStyle(.white.opacity(0.88))

            OPDPatternGridView(
                gridSize: gridSz,
                hideTrail: hidePattern,
                isDisabled: isVerifying || cooldownSec > 0 || forceNative,
                isError: isErrorState
            ) { nodes in
                submitPattern(nodes)
            }
            .id(handedness)
            .padding(14)
            .opdLockMaterial(RoundedRectangle(cornerRadius: 32, style: .continuous))
        }
    }

    @ViewBuilder
    private func nativePasswordContent(cardW: CGFloat) -> some View {
        VStack(spacing: 14) {
            HStack(spacing: 10) {
                Button {
                    editingUsername.toggle()
                } label: {
                    Image(systemName: editingUsername ? "person.fill" : "key.fill")
                        .font(.system(size: 16, weight: .semibold))
                        .foregroundStyle(.white.opacity(0.85))
                        .frame(width: 26, height: 26)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .focusEffectDisabled()
                .accessibilityLabel(editingUsername ? "切换输入密码" : "切换编辑用户名")
                if editingUsername {
                    TextField("输入 macOS 用户名", text: $nativeUsername)
                        .textFieldStyle(.plain)
                        .font(.system(size: 18, weight: .medium))
                        .foregroundStyle(.white)
                        .onSubmit { editingUsername = false }
                } else {
                    SecureField("输入 macOS 登录密码", text: $nativePassword)
                        .textFieldStyle(.plain)
                        .font(.system(size: 18, weight: .medium))
                        .foregroundStyle(.white)
                        .onSubmit { submitNativePassword() }
                }
                Button(action: {
                    if editingUsername {
                        editingUsername = false
                    } else {
                        submitNativePassword()
                    }
                }) {
                    Image(systemName: editingUsername ? "checkmark.circle.fill" : "arrow.right.circle.fill")
                        .font(.system(size: 26, weight: .semibold))
                        .foregroundStyle(.white)
                }
                .buttonStyle(.plain)
                .focusEffectDisabled()
                .disabled(editingUsername ? nativeUsername.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty : (nativePassword.isEmpty || isVerifying))
            }
            .padding(.horizontal, 18)
            .padding(.vertical, 14)
            .frame(width: min(cardW, 380))
            .opdLockMaterial(Capsule(), tint: .black.opacity(0.22))
            .overlay(Capsule().strokeBorder(Color.white.opacity(0.28), lineWidth: 1.0))

            OPDLockTouchKeyboard(text: editingUsername ? $nativeUsername : $nativePassword) {
                if editingUsername {
                    editingUsername = false
                } else {
                    submitNativePassword()
                }
            }
            .frame(width: cardW)
        }
    }

    @ViewBuilder
    private var bottomActionBar: some View {
        HStack(spacing: 12) {
            // Mode switch pill (PIN <-> Pattern)
            if !forceNative && mode != .nativePassword {
                if mode == .pin && status.patternEnabled {
                    pillButton(symbol: "point.3.connected.trianglepath.dotted", title: "手势解锁") {
                        enteredPin = ""
                        mode = .pattern
                    }
                } else if mode == .pattern && status.pinEnabled {
                    pillButton(symbol: "circle.grid.3x3.fill", title: "PIN 解锁") {
                        mode = .pin
                    }
                }
            }

            // One-handed bias switcher (only for PIN / Pattern)
            if mode != .nativePassword {
                OPDHandSelector(selection: handedness) { hand in
                    handedness = hand
                    onUpdatePrefs(mode == .pattern ? "pattern" : "pin", hand.rawValue, hidePattern)
                }
            }

            // Always-available "使用系统密码" / return button
            if mode == .nativePassword {
                if !forceNative && (status.pinEnabled || status.patternEnabled) {
                    pillButton(symbol: status.pinEnabled ? "circle.grid.3x3.fill" : "point.3.connected.trianglepath.dotted",
                               title: status.pinEnabled ? "返回 PIN" : "返回手势") {
                        nativePassword = ""
                        mode = status.pinEnabled ? .pin : .pattern
                    }
                }
            } else {
                pillButton(symbol: "keyboard", title: "使用系统密码") {
                    enteredPin = ""
                    mode = .nativePassword
                }
            }
        }
    }

    @ViewBuilder
    private func pillButton(symbol: String, title: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 7) {
                Image(systemName: symbol)
                    .font(.system(size: 14, weight: .semibold))
                Text(title)
                    .font(.system(size: 14, weight: .medium, design: .rounded))
            }
            .foregroundStyle(.white)
            .padding(.horizontal, 16)
            .frame(minHeight: 44)
            .contentShape(Capsule())
            .opdLockMaterial(Capsule(), interactive: true, tint: .black.opacity(0.18))
            .overlay(Capsule().strokeBorder(Color.white.opacity(0.22), lineWidth: 0.75))
        }
        .buttonStyle(.plain)
        .focusEffectDisabled()
    }
}

// MARK: - C Entrypoint for OPDUnlockMechanism.mm

// Allocate only the SwiftUI host while the daemon reads the current status.
// A fresh host per invocation has no view, input handlers or cached account state.
private typealias OPDUnlockHost = NSHostingView<OPDUnlockRootView?>

private func makeUnlockHost() -> OPDUnlockHost {
    let host = OPDUnlockHost(rootView: nil)
    // The borderless window always sets the frame. Intrinsic size and min/max
    // constraints would cause extra measurements on each change of input page.
    host.sizingOptions = []
    host.appearance = NSAppearance(named: .darkAqua)
    return host
}

@_cdecl("OPDPrepareUnlockHost")
public func OPDPrepareUnlockHost() -> Unmanaged<NSView> {
    Unmanaged.passRetained(makeUnlockHost())
}

@_cdecl("OPDCreateUnlockRootView")
public func OPDCreateUnlockRootView(
    _ preparedHost: NSView?,
    _ initialStatusJson: NSString,
    _ onVerifyPin: @escaping @convention(block) (NSString, @escaping @convention(block) (ObjCBool, NSString?, UInt32, UInt32, UInt32, ObjCBool) -> Void) -> Void,
    _ onVerifyPattern: @escaping @convention(block) (NSString, @escaping @convention(block) (ObjCBool, NSString?, UInt32, UInt32, UInt32, ObjCBool) -> Void) -> Void,
    _ onVerifyNative: @escaping @convention(block) (NSString, NSString, @escaping @convention(block) (ObjCBool, NSString?, UInt32, UInt32, UInt32, ObjCBool) -> Void) -> Void,
    _ onUpdatePrefs: @escaping @convention(block) (NSString, NSString, ObjCBool) -> Void,
    _ onFetchStatus: @escaping @convention(block) (@escaping @convention(block) (NSString) -> Void) -> Void
) -> Unmanaged<NSView> {
    let model = OPDUnlockStatusModel.parse(json: initialStatusJson as String)
    let root = OPDUnlockRootView(
        initialStatus: model,
        onVerifyPin: { pin, cb in
            onVerifyPin(pin as NSString) { ok, err, fc, cd, tl, fn in
                cb(ok.boolValue, err as String?, fc, cd, tl, fn.boolValue)
            }
        },
        onVerifyPattern: { pat, cb in
            onVerifyPattern(pat as NSString) { ok, err, fc, cd, tl, fn in
                cb(ok.boolValue, err as String?, fc, cd, tl, fn.boolValue)
            }
        },
        onVerifyNative: { user, pw, cb in
            onVerifyNative(user as NSString, pw as NSString) { ok, err, fc, cd, tl, fn in
                cb(ok.boolValue, err as String?, fc, cd, tl, fn.boolValue)
            }
        },
        onUpdatePrefs: { dm, hand, hp in
            onUpdatePrefs(dm as NSString, hand as NSString, ObjCBool(hp))
        },
        onFetchStatus: { cb in
            onFetchStatus { json in
                cb(json as String)
            }
        }
    )
    let hv = (preparedHost as? OPDUnlockHost) ?? makeUnlockHost()
    hv.rootView = root
    return Unmanaged.passRetained(hv)
}
