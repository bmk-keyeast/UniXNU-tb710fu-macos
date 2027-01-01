"""Execute the pen notification against service trees and property failures."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile
import unittest


class PenPublish(unittest.TestCase):
    def test_first_publish_scope_and_fallback(self):
        source = Path(__file__).resolve().parents[1] / "package/Tb710fuInput/Tb710fuInputProbe.cpp"
        driver = source.read_text(encoding="utf8")
        callback = driver[driver.index("static bool pen_interface_published("):
                          driver.index("static void forget_pen_service(")]
        start = driver[driver.index("bool start_hid_device("):driver.index("const OSMetaClass *find_meta_class(",
                                                                           driver.index("bool start_hid_device("))]
        self.assertIn("gIOFirstPublishNotification, match, pen_interface_published, device", driver)
        self.assertIn("gIOFirstPublishNotification, match, pen_service_published, device", driver)
        self.assertLess(start.index("if (device == gPenDevice) watch_pen_service"), start.index("device->start("))
        harness = r"""
#include <cassert>
#include <cstdint>
#include <cstring>
struct OSObject { virtual ~OSObject() = default; void release() {} };
#define OSDynamicCast(type, obj) dynamic_cast<type *>(obj)
struct OSNumber : OSObject {
    unsigned value;
    explicit OSNumber(unsigned v): value(v) {}
    unsigned unsigned64BitValue() { return value; }
    static OSNumber *withNumber(uint64_t n, unsigned) {
        static OSNumber tip(n); return &tip;
    }
};
struct OSDictionary : OSObject {
    OSObject *tip = nullptr;
    int other = 42;
    OSObject *getObject(const char *k) {
        assert(!strcmp(k, "DigitizerTipThreshold")); return tip;
    }
    static OSDictionary *withDictionary(OSDictionary *d) {
        static OSDictionary copy; copy = *d; return &copy;
    }
    bool setObject(const char *, OSObject *v) { tip = v; return true; }
};
struct IONotifier {};
static OSObject dispatchOff;
static OSObject *kOSBooleanFalse = &dispatchOff;
static int gStop, gPenPublishedTip = -1;
struct IOService {
    IOService *parent = nullptr;
    OSObject *direct = nullptr, *group = nullptr;
    bool fail = false;
    OSObject *dispatch = nullptr;
    IOService *getProvider() { return parent; }
    OSObject *copyProperty(const char *k) {
        return !strcmp(k,"DigitizerTipThreshold") ? direct : group;
    }
    bool setProperty(const char *k, OSObject *o) {
        if (!strcmp(k, "DigitizerCollectionDispatch")) {
            if (fail) return false;
            dispatch = o;
        } else if (!strcmp(k, "HIDEventServiceProperties")) {
            if (fail) return false;
            group = o;
        } else { assert(!strcmp(k, "DigitizerTipThreshold")); direct = o; }
        return true;
    }
    void removeProperty(const char *) { direct = nullptr; }
};
""" + callback + r"""
int main() {
    IOService pen, other, interface{&pen}, s{&interface};
    IOService finger{&other};
    auto request = [&](IOService &nub) { assert(pen_interface_published(&pen,nullptr,&nub,nullptr)); };
    request(finger);
    request(s);
    assert(!finger.dispatch && !s.dispatch);
    gStop = 1;
    request(interface);
    assert(!interface.dispatch);
    gStop = 0;
    interface.fail = true;
    request(interface);
    assert(!interface.dispatch);
    interface.fail = false;
    request(interface);
    assert(interface.dispatch == kOSBooleanFalse && !interface.direct && !interface.group);
    OSNumber baseline(75), user(33);
    OSDictionary props;
    props.tip = &baseline;
    s.group = &props;
    auto publish = [&] { assert(pen_service_published(&pen,nullptr,&s,nullptr)); };
    interface.parent = &other;
    publish();
    assert(!s.direct && s.group == &props);
    interface.parent = &pen;
    gStop = 1;
    publish();
    assert(!s.direct && s.group == &props);
    gStop = 0;
    props.tip = &user;
    publish();
    assert(!s.direct && s.group == &props);
    props.tip = &baseline;
    s.direct = &user;
    publish();
    assert(s.direct == &user && s.group == &props);
    s.direct = nullptr;
    s.fail = true;
    publish();
    assert(!s.direct && s.group == &props && gPenPublishedTip == -1);
    s.direct = &baseline;
    publish();
    assert(s.direct == &baseline && s.group == &props && gPenPublishedTip == -1);
    s.fail = false;
    publish();
    assert(gPenPublishedTip == 5 && static_cast<OSNumber *>(s.direct)->value == 5);
    auto saved = static_cast<OSDictionary *>(s.group);
    assert(saved != &props && props.tip == &baseline && saved->tip == s.direct && saved->other == 42);
    s = IOService{&interface};
    publish();
    assert(gPenPublishedTip == 5 && !s.group && static_cast<OSNumber *>(s.direct)->value == 5);
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "pen-publish.cpp"
            src.write_text(harness, encoding="utf8")
            binary = src.with_suffix(".exe")
            subprocess.run([*shlex.split(os.environ.get("CXX", "c++")),
                            *shlex.split(os.environ.get("CXXFLAGS", "")), "-std=c++17",
                            str(src), "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True)


if __name__ == "__main__":
    unittest.main()
