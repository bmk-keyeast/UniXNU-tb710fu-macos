import Darwin
import Foundation

// TB710FU only. Read the driver's applied domain separately from a request.
// From the current BSS record decode only its country IE. Never log a raw frame.
enum Country {
    // ISO 3166-1 assigned codes only. Locale also includes pseudo-locales and groups.
    static let codes = """
AD AE AF AG AI AL AM AO AQ AR AS AT AU AW AX AZ
BA BB BD BE BF BG BH BI BJ BL BM BN BO BQ BR BS BT BV BW BY BZ
CA CC CD CF CG CH CI CK CL CM CN CO CR CU CV CW CX CY CZ
DE DJ DK DM DO DZ EC EE EG EH ER ES ET FI FJ FK FM FO FR
GA GB GD GE GF GG GH GI GL GM GN GP GQ GR GS GT GU GW GY
HK HM HN HR HT HU ID IE IL IM IN IO IQ IR IS IT JE JM JO JP
KE KG KH KI KM KN KP KR KW KY KZ LA LB LC LI LK LR LS LT LU LV LY
MA MC MD ME MF MG MH MK ML MM MN MO MP MQ MR MS MT MU MV MW MX MY MZ
NA NC NE NF NG NI NL NO NP NR NU NZ OM PA PE PF PG PH PK PL PM PN PR PS PT PW PY
QA RE RO RS RU RW SA SB SC SD SE SG SH SI SJ SK SL SM SN SO SR SS ST SV SX SY SZ
TC TD TF TG TH TJ TK TL TM TN TO TR TT TV TW TZ UA UG UM US UY UZ
VA VC VE VG VI VN VU WF WS YE YT ZA ZM ZW
""".split(whereSeparator: { $0.isWhitespace }).map(String.init)
    static let locale = Locale(identifier: "zh_Hans")
    static func label(_ code: String) -> String {
        switch code {
        case "00": return "全球默认  00"
        case "XX", "": return "尚未识别"
        default: return (locale.localizedString(forRegionCode: code) ?? code) + "  " + code
        }
    }
    static func value(_ code: String) -> Int? {
        guard codes.contains(code) else { return nil }
        let b = Array(code.utf8)
        return Int(b[0]) << 8 | Int(b[1])
    }
    static func decode(_ n: Int) -> String? {
        guard n > 0, n <= 65535 else { return nil }
        let code = String(decoding: [UInt8(n >> 8), UInt8(n & 255)], as: UTF8.self)
        return value(code) == n ? code : nil
    }
}

enum Phase: Int, Codable {
    case automatic, queued, waiting, confirmed, timeout, conflict, unsupported, failed, offline, changed
}

struct Snapshot: Codable {
    let control: Bool
    let applied: String
    let detected: String?
    let request: String?
    let phase: Phase
    let active5: Int
    let passive5: Int
    let upperActive: [Int]
    let cooldown: Int
    let linked: Bool
    var accessPoint: String?
    var persistent = false
    var preference: String?
    var observed: String?
    var target: String?
    var source = 0
    var rejection = 0
    var table: String?
    var capabilities = 0
    var supportsManual: Bool { persistent && (capabilities & 2) != 0 }

    static let upper = [149, 153, 157, 161, 165]
    var busy: Bool { phase == .queued || phase == .waiting }
    var canRequest: Bool {
        control && !busy && cooldown == 0 && phase != .offline && phase != .unsupported && applied == "00"
    }
    var message: String {
        if !control { return "当前内核仅支持查看。保存的地区将在装有新版驱动和服务的系统上生效。" }
        if persistent {
            if rejection == 3 { return "固件不允许更改地区，当前信道规则保持不变。" }
            if rejection == 1 || rejection == 2 { return "固件没有所选地区的规则，当前地区未变。" }
            if rejection == 6 { return "驱动未能发送地区请求。请稍后重试。" }
            if rejection != 0 { return "固件拒绝了本次请求（代码 \(rejection)），请核对实际生效地区。" }
            if phase == .offline {
                return supportsManual ? "Wi-Fi 已关闭，打开时会读取已保存的设置。" : "无线尚未就绪，当前只能使用自动识别。"
            }
            if phase == .automatic && source == 3 { return "已恢复自动。等待新的地区信息，当前信道规则暂时不变。" }
            if phase == .queued && source == 3 { return "已恢复自动。正在等待无线设备空闲，以便提交识别结果。" }
            if phase == .confirmed && source == 1 { return "驱动已根据附近的无线网络确认地区。" }
            if phase == .automatic && applied == "00" {
                if let observed { return "附近网络标注为 \(observed)，正在等待稳定的地区信息。当前仍使用全球默认规则。" }
                return "尚未收到有效地区，当前使用全球默认规则。"
            }
            if phase == .unsupported { return "此设备未启用对应的地区接口，信道由固件管理。" }
        }
        switch phase {
        case .automatic: return "无线固件自动识别所在地，信道权限随实际地区更新。"
        case .queued: return "已排队，等待无线设备空闲。"
        case .waiting: return "正在等待固件确认，信道权限以回读结果为准。"
        case .confirmed: return "已确认，当前生效地区与所选地区一致。"
        case .timeout: return "未在时限内确认地区，请检查信道状态后重试。"
        case .conflict: return "检测到其他地区，已保留固件的选择。"
        case .unsupported: return "当前设备不支持按需重新识别。"
        case .failed: return "无线设备未完成请求，仍使用当前信道规则。"
        case .offline: return "无线设备尚未就绪，请先打开 Wi-Fi。"
        case .changed: return "生效地区已变化，之前的请求不再适用。"
        }
    }

    // v1 applied 11d request phase active5 passive5 upperMask cooldownSeconds linked
    static func parse(_ text: String) -> Self? {
        let fields = text.split(whereSeparator: { $0.isWhitespace })
        let v2 = fields.first == "v2"
        guard (v2 && fields.count == 17) || (fields.first == "v1" && fields.count == 10) else { return nil }
        let v = fields.dropFirst().compactMap { Int($0) }
        guard v.count == fields.count - 1, v.allSatisfy({ (0...65535).contains($0) }),
              let phase = Phase(rawValue: v[3]), v[4] + v[5] <= 64,
              v[8] <= 1, v[7] <= 60, v[6] < 32, v[6].nonzeroBitCount <= v[4] else { return nil }
        let applied = v[0] == 0x3030 ? "00" : Country.decode(v[0])
        let detected = Country.decode(v[1]), request = Country.decode(v[2])
        guard (v[0] == 0 || applied != nil), (v[1] == 0 || detected != nil),
              (v[2] == 0 || request != nil), (phase != .automatic || request == nil),
              (phase != .confirmed || (request != nil && applied == request)) else { return nil }
        var out = Self(control: true, applied: applied ?? "XX", detected: detected,
                    request: request, phase: phase, active5: v[4], passive5: v[5],
                    upperActive: upper.enumerated().compactMap { v[6] & (1 << $0.offset) != 0 ? $0.element : nil }, cooldown: v[7], linked: v[8] == 1)
        if v2 {
            guard [9, 10, 11].allSatisfy({ v[$0] == 0 || Country.decode(v[$0]) != nil }),
                  v[12] <= 3, v[13] <= 6, v[15] <= 7,
                  (v[12] != 2 || v[9] > 0), (v[12] != 1 || v[9] == 0),
                  (v[13] == 0 || phase == .failed),
                  (phase != .confirmed || v[12] == 0 || v[11] == v[0]) else { return nil }
            out.persistent = true
            out.preference = Country.decode(v[9])
            out.observed = Country.decode(v[10])
            out.target = Country.decode(v[11])
            out.source = v[12]
            out.rejection = v[13]
            out.table = v[14] == 0x3030 ? "00" : Country.decode(v[14])
            out.capabilities = v[15]
        }
        return out
    }

    // Apple80211 current network. Neither an AP nor the picker can establish
    // a regulatory domain. Show a valid, unique Country IE as context only.
    static func accessPointRegion(_ record: [UInt8]) -> String? {
        guard record.count == 0x8e8, record[0..<4].elementsEqual([1, 0, 0, 0]) else { return nil }
        let count = Int(record[0x8a]) | Int(record[0x8b]) << 8
        guard count <= 2048 else { return nil }
        var offset = 0x8c, result: String?
        let end = offset + count
        while offset < end {
            guard end - offset >= 2 else { return nil }
            let type = record[offset], size = Int(record[offset + 1])
            offset += 2
            guard size <= end - offset else { return nil }
            if type == 7 {
                guard result == nil, size >= 3,
                      let code = Country.decode(Int(record[offset]) << 8 | Int(record[offset + 1])) else { return nil }
                result = code
            }
            offset += size
        }
        return result
    }

    static func read() -> Self? {
        var buf = [CChar](repeating: 0, count: 192)
        var size = buf.count
        let rc = sysctlbyname("kern.tb710fu_wifi_region_status", &buf, &size, nil, 0)
        var status: Self?
        if rc == 0 {
            guard size > 0, size <= buf.count, buf[size - 1] == 0,
                  let valid = parse(String(cString: buf)) else { return nil }
            status = valid
        } else if errno != ENOENT { return nil }

        // pl532 has GET 51 and GET 207, but no write support. Verify the
        // interface before decoding the board-specific Apple80211 layout.
        let fd = socket(AF_INET, SOCK_DGRAM, 0)
        guard fd >= 0 else { return status }
        defer { close(fd) }
        func get(_ type: UInt32, _ size: Int) -> [UInt8]? {
            var data = [UInt8](repeating: 0, count: size)
            var words = [UInt64](repeating: 0, count: 5)
            let rc = data.withUnsafeMutableBytes { payload in
                words.withUnsafeMutableBytes { wire in
                    wire[0] = 101; wire[1] = 110; wire[2] = 48  // en0
                    wire.storeBytes(of: type, toByteOffset: 16, as: UInt32.self)
                    wire.storeBytes(of: UInt32(size), toByteOffset: 24, as: UInt32.self)
                    wire.storeBytes(of: UInt(bitPattern: payload.baseAddress!), toByteOffset: 32, as: UInt.self)
                    return ioctl(fd, 0xc02869c9, wire.baseAddress!)
                }
            }
            return rc == 0 ? data : nil
        }
        guard let version = get(43, 256), version.starts(with: "nativewifi 1\0".utf8),
              let hardware = get(44, 256), hardware.starts(with: "WCN7850\0".utf8) else { return status }
        let bss = get(103, 0x8e8)
        let reported = bss.flatMap(accessPointRegion)
        if var result = status {
            result.accessPoint = reported
            return result
        }
        guard let cc = get(51, 3), let table = get(207, 0x2720) else { return nil }
        let count = Int(table[12]) | (Int(table[13]) << 8)
        guard (1...64).contains(count) else { return nil }
        var active = [Int](), passive = 0
        for i in 0..<count {
            let number = Int(table[0x32e + i]), listen = table[0x7de + i]
            guard listen <= 1, number > 0 else { return nil }
            if (32...177).contains(number) {
                if listen != 0 || table[0x64e + i] != 0 { passive += 1 }
                else { active.append(number) }
            }
        }
        return Self(control: false, applied: Country.decode(Int(cc[0]) << 8 | Int(cc[1])) ?? "XX",
                    detected: nil, request: nil, phase: .automatic, active5: active.count,
                    passive5: passive, upperActive: upper.filter { active.contains($0) }, cooldown: 0, linked: bss != nil, accessPoint: reported)
    }
}

// A setting is exactly "00\n" (automatic) or an assigned uppercase ISO
// country and LF. It is data and is never executed by the root service.
enum Preference {
    static let file = "/Library/Preferences/org.unixnu.tb710fu.wifi-region"
    static let historyKey = "recentRegions"
    static func recent(_ old: [String], adding: String? = nil) -> [String] {
        var list = [String]()
        for value in [adding].compactMap({ $0 }) + old {
            if Country.value(value) != nil && !list.contains(value) { list.append(value) }
            if list.count == 5 { break }
        }
        return list
    }
    static func decode(_ bytes: [UInt8]) -> String? {
        guard bytes.count == 3, bytes[2] == 10 else { return nil }
        let code = String(decoding: bytes.prefix(2), as: UTF8.self)
        return (code == "00" || Country.value(code) != nil) ? code : nil
    }
    static func saved() -> String? {
        let fd = open(file, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW_ANY)
        guard fd >= 0 else { return errno == ENOENT ? "00" : nil }
        defer { close(fd) }
        var info = stat()
        var bytes = [UInt8](repeating: 0, count: 4)
        guard fstat(fd, &info) == 0, (info.st_mode & S_IFMT) == S_IFREG,
              info.st_uid == 0, info.st_nlink == 1, (info.st_mode & 0o022) == 0, info.st_size == 3,
              Darwin.read(fd, &bytes, 4) == 3 else { return nil }
        return decode(Array(bytes.prefix(3)))
    }

    // Only a checked two-letter code or "00" and its integer can cross
    // the authorization boundary. No path refers to an app or user binary.
    static func command(_ code: String, submit: Bool) -> String? {
        guard let value = (code == "00" ? 0 : Country.value(code)) else { return nil }
        let request = submit ? "/usr/sbin/sysctl -w kern.tb710fu_wifi_region_preference=\(value) >/dev/null" : ":"
        return """
        set -eu
        umask 077
        f=\(file)
        test ! -L "$f"
        if test -e "$f"; then
          test -f "$f" && test "$(/usr/bin/stat -f %u "$f")" = 0 && test "$(/usr/bin/stat -f %l "$f")" = 1 || exit 1
        fi
        t=$(/usr/bin/mktemp /Library/Preferences/.tb710fu-region.XXXXXXXX)
        trap '/bin/rm -f "$t"' EXIT
        /usr/bin/printf '%s\\n' '\(code)' >"$t"
        /usr/sbin/chown root:wheel "$t"
        /bin/chmod 0644 "$t"
        \(request)
        /bin/mv -f "$t" "$f"
        """
    }
    static func script(_ code: String, submit: Bool) -> String? {
        guard let command = command(code, submit: submit) else { return nil }
        let escaped = command.replacingOccurrences(of: "\\", with: "\\\\")
            .replacingOccurrences(of: "\"", with: "\\\"")
            .replacingOccurrences(of: "\n", with: "\\n")
        return "do shell script \"" + escaped + "\" with administrator privileges"
    }
}
