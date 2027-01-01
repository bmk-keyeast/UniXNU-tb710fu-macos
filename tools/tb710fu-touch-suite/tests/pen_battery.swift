// SPDX-License-Identifier: BSD-2-Clause-Patent
// No permission prompt or Bluetooth manager. Never call start() in this test.
import Foundation
import CoreBluetooth

@main
enum PenBatteryTests {
    @MainActor static func main() {
        let reader = TBPenBattery.shared
        reader.stop()
        reader.stop()
        precondition(!reader.connected && reader.level == nil && reader.charging == nil)

        let pro = "Lenovo Tab Pen Pro"
        let plus = "Lenovo Tab Pen Plus"
        precondition(TBPenBAS.select([]) == .none)
        precondition(TBPenBAS.select([nil, "", "Pen", "Lenovo", "Lenovo Tab Pen",
                                     "OPPO Pencil 3", "Wireless " + pro, plus + " case"]) == .none)
        for name in [pro, plus, pro + " 2", "Lenovo Precision Pen 3", "  LENOVO TAB PEN PLUS "] {
            precondition(TBPenBAS.select(["Keyboard", nil, name]) == .one(2))
        }
        precondition(TBPenBAS.select([pro, plus]) == .multiple)
        precondition(TBPenBAS.select([pro, pro]) == .multiple)
        precondition(TBPenBAS.select(["PICASSO", "Tab Pen Pro", "Lenovo Tab Pen Pro 3"]) == .none)
        precondition(TBPenHint.find(local: "  Lenovo  Tab Pen PRO  ", cached: plus, services: []) == .named(.pro))
        precondition(TBPenHint.find(local: "Tab", cached: pro, services: []) == .named(.pro))
        for short in ["Lenovo Tab Pen", "Lenovo Tab Pen P", "Lenovo Tab Pen Pr", "Tab Pen Pro"] {
            precondition(TBPenHint.find(local: short, cached: nil, services: []) == .service)
            precondition(TBPenBAS.select([short]) == .none)
        }
        for other in ["Tablet", "Lenovo", "Lenovo Tab Pen case", "Lenovo Tab Pen Pro 3"] {
            precondition(TBPenHint.find(local: other, cached: nil, services: [CBUUID(string: "1812")]) == nil)
        }
        precondition(TBPenHint.find(local: nil, cached: nil,
            services: [CBUUID(string: "1812"), CBUUID(string: "180F"), CBUUID(string: "FE40")]) == nil)
        for alias in ["Parker-V1", "picasso", "Lenovo Tab Pen Pr", "Tab Pen Pro 2", "联想手写笔"] {
            precondition(TBPenHint.find(local: nil, cached: alias, services: []) == .service)
            precondition(TBPenBAS.select([alias]) == .none)
        }
        precondition(TBPenHint.find(local: "Parker keyboard", cached: nil, services: []) == nil)
        for id in TBPenHint.services {
            precondition(TBPenHint.find(local: nil, cached: nil, services: [id]) == .service)
            precondition(TBPenHint.find(local: pro, cached: nil, services: [id]) == .named(.pro))
        }
        for (model, lo, hi) in [(TBPenModel.pro, UInt8(0xa1), UInt8(0x61)), (.pro2, 0x2e, 0x62),
                                (.plus, 0x7f, 0x61), (.precision3, 0x2b, 0x61)] {
            let pnp = Data([2, 0xef, 0x17, lo, hi, 0x01, 0x10])
            precondition(TBPenModel.verified(pnp, expected: nil) == model)
            var bluetooth = pnp
            bluetooth[0] = 1
            precondition(TBPenModel.verified(bluetooth, expected: model) == model)
            for source in [UInt8(0), 3, 255] {
                var invalid = bluetooth
                invalid[0] = source
                precondition(TBPenModel.verified(invalid, expected: model) == nil)
            }
            for offset in 1...4 {
                var bad = bluetooth
                bad[offset] ^= 0xff
                precondition(TBPenModel.verified(bad, expected: nil) == nil)
            }
            precondition(TBPenModel.verified(bluetooth.dropLast(), expected: nil) == nil)
            for expected in TBPenModel.allCases {
                precondition(TBPenModel.verified(pnp, expected: expected) == (model == expected ? model : nil))
                precondition(TBPenModel.verified(bluetooth, expected: expected) == (model == expected ? model : nil))
            }
            for offset in 0...4 {
                var corrupt = pnp
                corrupt[offset] ^= 0xff
                precondition(TBPenModel.verified(corrupt, expected: nil) == nil)
            }
            precondition(TBPenModel.verified(pnp.dropLast(), expected: nil) == nil)
            precondition(TBPenModel.verified(pnp + Data([0]), expected: nil) == nil)
        }
        precondition(TBPenBAS.usable(.read) && TBPenBAS.usable(.indicate) && TBPenBAS.usable(.notify))
        precondition(!TBPenBAS.usable(.write))
        precondition(!TBPenBAS.canNotify([.notify, .notifyEncryptionRequired]))
        precondition(!TBPenBAS.canNotify([.indicate, .indicateEncryptionRequired]))
        precondition(TBPenBAS.usable([.read, .notifyEncryptionRequired]))
        reader.dockChanged(attached: true)
        reader.dockChanged(attached: false)
        precondition(!reader.connected && reader.charging == nil)

        for n in 0...255 {
            let raw = Data([UInt8(n)])
            precondition(TBPenBAS.level(raw) == (n <= 100 ? n : nil))
            precondition(TBPenBAS.charging(raw, legacy: true) == (n == 0x30 ? true : nil))
        }
        for bad in [nil, Data(), Data([0x30, 0])] as [Data?] {
            precondition(TBPenBAS.level(bad) == nil)
            precondition(TBPenBAS.charging(bad, legacy: true) == nil)
            precondition(TBPenBAS.charging(bad, legacy: false) == nil)
        }
        func charge(_ bytes: [UInt8]) -> Bool? {
            TBPenBAS.charging(Data(bytes), legacy: false)
        }
        precondition(charge([0, 0x21, 0]) == true)
        precondition(charge([0, 0x41, 0]) == false)
        precondition(charge([0, 0x61, 0]) == false)
        precondition(charge([0, 1, 0]) == nil)       // present, state unknown
        precondition(charge([0, 0x20, 0]) == nil)    // absent
        precondition(charge([0, 0x21, 0x80]) == nil) // reserved power bit
        precondition(charge([8, 0x21, 0]) == nil)    // unknown format
        precondition(charge([2, 0x21, 0, 101]) == nil)
        for flags in 0...7 {
            var frame: [UInt8] = [UInt8(flags), 0x21, 0]
            if flags & 1 != 0 { frame += [0, 1] }
            if flags & 2 != 0 { frame += [75] }
            if flags & 4 != 0 { frame += [0] }
            precondition(charge(frame) == true)
            precondition(TBPenBAS.status(Data(frame), legacy: false)?.percent == (flags & 2 != 0 ? 75 : nil))
            precondition(charge(Array(frame.dropLast())) == nil)
            precondition(charge(frame + [0]) == nil)
        }

        let t = ContinuousClock.now
        var both = TBPenLevels()
        precondition(TBPenBAS.status(Data([2, 1, 0, 0]), legacy: false)?.percent == 0)
        precondition(TBPenBAS.status(Data([3, 0x21, 0, 0, 1, 100]), legacy: false)?.percent == 100)
        precondition(TBPenBAS.status(Data([2, 0x21, 0, 101]), legacy: false) == nil)
        precondition(TBPenBAS.status(Data([2, 0x20, 0, 75]), legacy: false) == nil)
        both.update(62, status: false, at: t)
        both.update(72, status: true, at: t + .seconds(30))
        precondition(both.current(at: t + .seconds(31)) == 62)
        precondition(both.current(at: t + .seconds(60)) == 72)
        precondition(both.current(at: t + .seconds(90)) == nil)
        var level = TBPenReading<Int>()
        var charging = TBPenReading<Bool>()
        level.set(0, at: t)
        charging.set(false, at: t)
        precondition(level.current(at: t) == 0)
        level.set(64, at: t + .seconds(30))
        precondition(charging.current(at: t + .seconds(59)) == false)
        precondition(charging.current(at: t + .seconds(60)) == nil)
        precondition(level.current(at: t + .seconds(60)) == 64)
        precondition(level.current(at: t + .seconds(90)) == nil)
        level.set(100, at: t)
        level.set(nil, at: t + .seconds(1))
        precondition(level.current(at: t + .seconds(2)) == nil)
        print("PASS Lenovo pen selection, BAS readings, independent expiry and idle stop")
    }
}
