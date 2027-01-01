import Foundation

@main
enum Tests {
    // Test the exact quoting without requesting privileges. Exercise the
    // transaction only in an isolated directory using the current uid.
    static func checkSave() throws {
        let fm = FileManager.default
        let dir = fm.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try fm.createDirectory(at: dir, withIntermediateDirectories: false)
        defer { try? fm.removeItem(at: dir) }
        let result = dir.appendingPathComponent("org.unixnu.tb710fu.wifi-region")
        func run(_ code: String, submit: Bool, accept: Bool) throws -> Int32 {
            let source = Preference.script(code, submit: submit)!
            var error: NSDictionary?
            let script = NSAppleScript(source: source)!
            precondition(script.compileAndReturnError(&error) && error == nil)
            let raw = Preference.command(code, submit: submit)!
            let shell = raw.replacingOccurrences(of: "/Library/Preferences/", with: "./")
                .replacingOccurrences(of: "/usr/sbin/chown root:wheel", with: "/usr/bin/true")
                .replacingOccurrences(of: "/usr/sbin/sysctl", with: accept ? "/usr/bin/true" : "/usr/bin/false")
                .replacingOccurrences(of: "%u \"$f\")\" = 0", with: "%u \"$f\")\" = \(getuid())")
            precondition(!shell.contains("/Library/") && !shell.contains("chown") && !shell.contains("/sysctl"))
            let proc = Process()
            proc.currentDirectoryURL = dir
            proc.executableURL = URL(fileURLWithPath: "/bin/sh")
            proc.arguments = ["-c", shell]
            try proc.run()
            proc.waitUntilExit()
            return proc.terminationStatus
        }
        let first = try run("CN", submit: false, accept: false)
        precondition(first == 0 && fm.contents(atPath: result.path) == Data("CN\n".utf8))
        let failed = try run("JP", submit: true, accept: false)
        precondition(failed != 0 && fm.contents(atPath: result.path) == Data("CN\n".utf8))
        let auto = try run("00", submit: true, accept: true)
        precondition(auto == 0 && fm.contents(atPath: result.path) == Data("00\n".utf8))
        let files = try fm.contentsOfDirectory(atPath: dir.path)
        precondition(files == [result.lastPathComponent])
        let backup = dir.appendingPathComponent("original")
        try fm.moveItem(at: result, to: backup)
        try fm.createSymbolicLink(at: result, withDestinationURL: backup)
        let linked = try run("CN", submit: true, accept: true)
        precondition(linked != 0 && fm.contents(atPath: backup.path) == Data("00\n".utf8))
        print("PASS AppleScript compilation, isolated save, rejected write, automatic restore and symlink refusal")
    }
    static func main() throws {
        try checkSave()
        precondition(Country.codes.count == 249 && Set(Country.codes).count == 249)
        for code in Country.codes {
            precondition(Country.decode(Country.value(code)!) == code)
        }
        for bad in ["", "00", "XX", "ZZ", "cn", "CN ", "CHN", "C\n", "US;id", "ＣＮ", "EU", "XA", "QZ"] {
            precondition(Country.value(bad) == nil)
        }
        let world = Snapshot.parse("v1 12336 0 0 0 0 27 0 0 0")!
        precondition(world.canRequest && world.upperActive.isEmpty && !world.busy)
        func checkIE(_ bytes: [UInt8]) -> String? {
            var row = [UInt8](repeating: 0, count: 0x8e8)
            row[0] = 1
            row[0x8a] = UInt8(bytes.count)
            row.replaceSubrange(0x8c..<(0x8c + bytes.count), with: bytes)
            return Snapshot.accessPointRegion(row)
        }
        let country: [UInt8] = [7, 6, 67, 78, 32, 1, 11, 20]
        precondition(checkIE([0,0] + country) == "CN")
        precondition(checkIE(country + country) == nil && checkIE(country + [9]) == nil)
        precondition(checkIE([7,3,67,78]) == nil && checkIE([7,3,88,88,32]) == nil)
        precondition(Snapshot.accessPointRegion([]) == nil)
        let cn = Country.value("CN")!
        precondition(cn == 17230)
        precondition(Snapshot.parse("v1 12336 0 0 0 0 27 0 42 0")?.canRequest == false)
        precondition(Snapshot.parse("v1 12336 0 0 0 0 27 0 61 0") == nil)
        precondition(Snapshot.parse("v1 0 0 0 0 0 0 0 0 0")?.canRequest == false)
        precondition(Snapshot.parse("v1 \(cn) \(cn) 0 0 9 4 31 0 0")?.canRequest == false)
        precondition(Snapshot.parse("v1 12336 0 0 0 0 27 0 0 1")?.linked == true)
        precondition(Snapshot.parse("v1 12336 0 0 0 0 27 0 0 2") == nil)
        let waiting = Snapshot.parse("v1 12336 0 \(cn) 2 0 27 0 0 0")!
        precondition(waiting.busy && !waiting.canRequest && waiting.applied == "00")
        let done = Snapshot.parse("v1 \(cn) \(cn) \(cn) 3 9 4 31 0 0")!
        precondition(done.phase == .confirmed && done.upperActive == [149,153,157,161,165])
        for phase in 4...9 {
            let got = Snapshot.parse("v1 12336 0 \(cn) \(phase) 0 27 0 0 0")!
            precondition(!got.busy && got.phase != .confirmed && !got.message.isEmpty)
        }
        for text in ["v2 0 0 0 0 0 0 0 0 0", "v1 0 0 0 0 0 1 0 0", "v1 0 0 0 0 0 -1 0 0 0",
                     "v1 12336 0 \(cn) 3 9 4 5 0 0", "v1 0 0 0 0 0 27 31 0 0", "v1 0 0 0 0 39 27 0 0 0",
                     "v1 0 0 0 0 5 0 32 0 0", "v1 12336 0 \(cn) 0 0 0 0 0 0", "v1 0 0 0 99 0 0 0 0 0"] {
            precondition(Snapshot.parse(text) == nil)
        }
        let v2 = Snapshot.parse("v2 17230 0 17230 3 9 4 31 0 1 17230 17230 17230 2 0 17230 7")!
        precondition(v2.preference == "CN" && v2.applied == "CN" && v2.persistent && v2.supportsManual)
        let refused = Snapshot.parse("v2 12336 0 17230 7 0 27 0 0 1 17230 17230 17230 2 3 12336 7")!
        precondition(refused.message.contains("不允许") && refused.applied == "00")
        precondition(Snapshot.parse("v2 12336 0 17230 3 0 27 0 0 0 17230 17230 17230 2 0 17230 7") == nil)
        precondition(Snapshot.parse("v2 12336 0 0 0 0 27 0 0 0 0 0 0 0 0 12336 0")?.supportsManual == false)
        // Offline alone does not establish permission to save a manual hint.
        precondition(Snapshot.parse("v2 0 0 0 8 0 0 0 0 0 17230 0 0 2 0 0 0")?.supportsManual == false)
        precondition(Snapshot.parse("v2 0 0 0 8 0 0 0 0 0 0 0 0 0 0 0 0")?.supportsManual == false)
        precondition(Snapshot.parse("v2 0 0 0 8 0 0 0 0 0 0 0 0 0 0 0 2")?.supportsManual == true)
        precondition(Snapshot.parse("v2 0 0 0 8 0 0 0 0 0 17230 0 0 2 0 0 2")?.supportsManual == true)
        precondition(Snapshot.parse("v2 12336 0 0 0 0 27 0 0 0 12336 0 0 0 0 12336 7") == nil)
        precondition(Preference.recent(["CN","JP","BD","NZ","AU","US","CA","CN"], adding: "JP") == ["JP","CN","BD","NZ","AU"])
        precondition(Preference.recent(["CN","CN","00","XX","cn","US","JP"], adding: "00") == ["CN","US","JP"])
        for code in Country.codes + ["00"] {
            precondition(Preference.decode(Array((code + "\n").utf8)) == code)
            let command = Preference.command(code, submit: true)!
            precondition(command.contains("kern.tb710fu_wifi_region_preference=\(Country.value(code) ?? 0) >"))
            precondition(!command.contains("/Applications") && !command.contains("disassociate"))
            precondition(Preference.command(code, submit: false)?.contains("sysctl") == false)
        }
        for code in ["X1","AA","US\n","CN;id","'","", "XX","JP/"] {
            precondition(Preference.script(code, submit: true) == nil)
        }
        for raw in ["CN","CN\n\n","00\r","CN\0","cn\n"] { precondition(Preference.decode(Array(raw.utf8)) == nil) }
        print("PASS preference storage, recent five, startup, pending change, refused request and v1/v2 compatibility")
        print("PASS: 249 countries, readback, no stale confirmation, malformed frames")
    }
}
