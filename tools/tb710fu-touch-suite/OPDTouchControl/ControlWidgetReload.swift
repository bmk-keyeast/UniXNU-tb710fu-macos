// SPDX-License-Identifier: BSD-2-Clause-Patent
import Foundation
import WidgetKit

// Publishing the state file is synchronous. Request WidgetKit refreshes off
// the display transaction's thread, merging queued requests with a bit mask.
private let controlRefresh: DispatchSourceUserDataOr = {
    let queue = DispatchQueue(label: "org.unixnu.opdtouch.control-refresh", qos: .utility)
    let source = DispatchSource.makeUserDataOrSource(queue: queue)
    source.setEventHandler {
        if #available(macOS 26.0, *) {
            if source.data & 2 != 0 {
                ControlCenter.shared.reloadAllControls()
            } else {
                ControlCenter.shared.reloadControls(ofKind: "org.unixnu.OPDTouchControl.RotationLockToggle")
            }
        }
    }
    source.activate()
    return source
}()

@_cdecl("opd_reload_control_center")
public func opd_reload_control_center(_ angleOnly: Bool) {
    controlRefresh.or(data: angleOnly ? 1 : 2)
}
