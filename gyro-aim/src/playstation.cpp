// Report layout and calibration as documented by Linux's hid-playstation driver and SDL.
#include "playstation.hpp"
#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>
namespace gyro {
namespace {
int s16(const uint8_t* p) { return int16_t(uint16_t(p[0] | p[1] << 8)); }
uint64_t now_ns() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
struct Handle {
    HANDLE h;
    explicit Handle(HANDLE v) : h(v) {}
    Handle(const Handle&) = delete;
    ~Handle() { if (ok()) CloseHandle(h); }
    bool ok() const { return h && h != INVALID_HANDLE_VALUE; }
};
struct Found { std::wstring path; SonyPad pad = SonyPad::none; uint16_t vendor = 0, product = 0; USHORT input = 0, feature = 0; };
Found find() {
    Found found;
    GUID guid;
    HidD_GetHidGuid(&guid);
    const HDEVINFO set = SetupDiGetClassDevsW(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return found;
    SP_DEVICE_INTERFACE_DATA item{};
    item.cbSize = sizeof(item);
    for (DWORD i = 0; found.pad == SonyPad::none && SetupDiEnumDeviceInterfaces(set, nullptr, &guid, i, &item); i++) {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &item, nullptr, 0, &size, nullptr);
        if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;
        std::vector<uint8_t> memory(size);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(memory.data());
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &item, detail, size, nullptr, nullptr)) continue;
        Handle h{CreateFileW(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr)};
        HIDD_ATTRIBUTES a{};
        a.Size = sizeof(a);
        if (!h.ok() || !HidD_GetAttributes(h.h, &a)) continue;
        const auto pad = sony_pad(a.VendorID, a.ProductID);
        PHIDP_PREPARSED_DATA data = nullptr;
        if (pad == SonyPad::none || !HidD_GetPreparsedData(h.h, &data)) continue;
        HIDP_CAPS caps{};
        const bool good = HidP_GetCaps(data, &caps) == HIDP_STATUS_SUCCESS && caps.UsagePage == 1 && caps.Usage == 5;
        HidD_FreePreparsedData(data);
        if (good) found = {detail->DevicePath, pad, a.VendorID, a.ProductID, caps.InputReportByteLength, caps.FeatureReportByteLength};
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}
}
SonyPad sony_pad(uint16_t vendor, uint16_t product) {
    if (vendor != 0x054c) return SonyPad::none;
    if (product == 0x0ce6 || product == 0x0df2) return SonyPad::dualsense;                       // DualSense, Edge
    if (product == 0x05c4 || product == 0x09cc || product == 0x0ba0) return SonyPad::dualshock4; // both versions, USB adapter
    return SonyPad::none;
}
SonyScale sony_calibration(const uint8_t* r, size_t size, bool paired) {
    SonyScale s;
    if (!r || size < 35) return s;
    const double speed = s16(r + 19) + s16(r + 21);
    for (int i = 0; i < 3; i++) {
        const int bias = s16(r + 1 + 2 * i);
        const int plus = s16(r + (paired ? 7 + 4 * i : 7 + 2 * i)), minus = s16(r + (paired ? 9 + 4 * i : 13 + 2 * i));
        const double range = std::abs(plus - bias) + std::abs(minus - bias), scale = range > 0 ? speed / range : 0;
        // A copy may answer with zeros or nonsense: keep the nominal scale then.
        if (scale > 0.5 / 16.384 && scale < 2 / 16.384) s.gyro[i] = scale;
        const int up = s16(r + 23 + 4 * i), down = s16(r + 25 + 4 * i);
        if (up - down > 8192 && up - down < 32768) { s.accel[i] = 2. / (up - down); s.accel_zero[i] = (up + down) / 2.; }
    }
    return s;
}
bool decode_sony(SonyPad pad, const uint8_t* r, size_t size, const SonyScale& scale, Sample& s, uint32_t& ticks) {
    if (!r || size < 64 || pad == SonyPad::none) return false;
    const bool five = pad == SonyPad::dualsense;
    const uint8_t* c;
    // 0x01 is the full report by cable only; over Bluetooth it is a short one without motion.
    if (r[0] == 0x01 && size == 64) c = r + 1;
    else if (five && r[0] == 0x31 && size >= 78) c = r + 2;
    else if (!five && r[0] == 0x11 && size >= 78) c = r + 3;
    else return false;
    if (!five && r[0] == 0x01 && (r[31] & 0x04)) return false; // USB adapter without a controller
    const uint8_t *buttons = c + (five ? 7 : 4), *triggers = c + (five ? 4 : 7), *gyro = c + (five ? 15 : 12), *accel = gyro + 6;
    constexpr double rad = 3.14159265358979323846 / 180;
    const auto at = s.timestamp_ns;
    s = {};
    s.timestamp_ns = at;
    for (int i = 0; i < 3; i++) {
        s.gyro[i] = s16(gyro + 2 * i) * scale.gyro[i] * rad;
        s.accel[i] = (s16(accel + 2 * i) - scale.accel_zero[i]) * scale.accel[i] * 9.80665;
    }
    s.accel_valid = true;
    ticks = five ? uint32_t(c[27]) | uint32_t(c[28]) << 8 | uint32_t(c[29]) << 16 | uint32_t(c[30]) << 24 : uint32_t(c[9]) | uint32_t(c[10]) << 8;
    auto& b = s.controls;
    b.connected = true;
    b.left_trigger = triggers[0] / 255.f;
    b.right_trigger = triggers[1] / 255.f;
    const int hat = buttons[0] & 15;
    b.up = hat == 7 || hat == 0 || hat == 1;
    b.right = hat >= 1 && hat <= 3;
    b.down = hat >= 3 && hat <= 5;
    b.left = hat >= 5 && hat <= 7;
    b.calibrate = (buttons[0] & 0x10) != 0; // square
    b.accept = (buttons[0] & 0x20) != 0;    // cross
    b.back = (buttons[0] & 0x40) != 0;      // circle
    b.defaults = (buttons[0] & 0x80) != 0;  // triangle
    b.lb = (buttons[1] & 1) != 0;
    b.rb = (buttons[1] & 2) != 0;
    b.share = (buttons[1] & 0x10) != 0;
    b.menu = (buttons[1] & 0x20) != 0;
    b.left_stick = (buttons[1] & 0x40) != 0;
    b.right_stick = (buttons[1] & 0x80) != 0;
    b.touchpad = (buttons[2] & 2) != 0;
    // Two fingers of four bytes each; the top bit of the first says that the finger is up.
    const uint8_t* fingers = c + (five ? 32 : 34);
    b.touching = (five || c[32] != 0) && (!(fingers[0] & 0x80) || !(fingers[4] & 0x80));
    if (five) { b.l4 = (buttons[2] & 0x40) != 0; b.r4 = (buttons[2] & 0x80) != 0; } // Edge paddles
    return true;
}
struct PlayStation::Impl {
    std::function<void(const Sample&)> callback;
    std::thread worker;
    HANDLE stop = nullptr;
    mutable std::mutex mutex;
    HardwareStatus status;
    uint64_t last = 0;

    // One connection; returns when the controller goes away or stop is set.
    void session(const Found& f) {
        HANDLE raw = INVALID_HANDLE_VALUE;
        for (DWORD access : {GENERIC_READ | GENERIC_WRITE, DWORD(GENERIC_READ)})
            if (raw == INVALID_HANDLE_VALUE) raw = CreateFileW(f.path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        Handle device{raw};
        Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        const bool five = f.pad == SonyPad::dualsense, cable = f.input == 64;
        const std::string name = f.product == 0x0df2 ? "DualSense Edge" : five ? "DualSense" : "DualShock 4";
        const bool open = device.ok() && event.ok();
        {
            std::lock_guard lock(mutex);
            status.vendor = f.vendor;
            status.product = f.product;
            status.name = name;
            status.message = name + (open ? " found; waiting for motion data" : " found, but another program keeps it to itself");
            if (open) ++status.generation;
        }
        if (!open) return;
        // Asking for the calibration also switches a Bluetooth controller to its full report.
        SonyScale scale;
        std::vector<uint8_t> feature(std::max<size_t>(f.feature, 64));
        feature[0] = !five && cable ? 0x02 : 0x05;
        if (HidD_GetFeature(device.h, feature.data(), ULONG(feature.size()))) scale = sony_calibration(feature.data(), feature.size(), five || !cable);
        std::vector<uint8_t> report(std::max<size_t>(f.input, 64));
        uint64_t sensor = 0, arrived = 0;
        uint32_t before = 0;
        int quiet = 0;
        for (;;) {
            OVERLAPPED io{};
            io.hEvent = event.h;
            ResetEvent(event.h);
            DWORD bytes = 0;
            if (!ReadFile(device.h, report.data(), f.input, nullptr, &io) && GetLastError() != ERROR_IO_PENDING) return;
            const HANDLE waits[]{event.h, stop};
            const DWORD r = WaitForMultipleObjects(2, waits, FALSE, 1000);
            if (r != WAIT_OBJECT_0) {
                CancelIoEx(device.h, &io);
                GetOverlappedResult(device.h, &io, &bytes, TRUE);
                if (r != WAIT_TIMEOUT || ++quiet > 3) return;
                continue;
            }
            if (!GetOverlappedResult(device.h, &io, &bytes, FALSE)) return;
            quiet = 0;
            Sample s;
            s.timestamp_ns = now_ns();
            uint32_t ticks = 0;
            if (!decode_sony(f.pad, report.data(), bytes, scale, s, ticks)) continue;
            // DualSense: 32 bits of 1/3 us. DualShock 4: 16 bits of 16/3 us. Both start over when full.
            const uint64_t passed = five ? uint64_t(uint32_t(ticks - before)) * 1000 / 3 : uint64_t(uint16_t(ticks - before)) * 16000 / 3;
            before = ticks;
            const bool first = sensor == 0, clock = passed > 0 && passed < 250'000'000;
            sensor = first ? 1 : sensor + (clock ? passed : s.timestamp_ns - arrived);
            arrived = s.timestamp_ns;
            s.sensor_ns = first || passed ? sensor : 0; // a copy without a clock: arrival counts
            s.period_ns = 0;
            s.id = uint32_t(f.vendor) << 16 | f.product;
            {
                std::lock_guard lock(mutex);
                last = s.timestamp_ns;
                ++status.samples;
                if (!status.has_gyro) { status.has_gyro = true; status.message = name + ": receiving gyro data"; }
            }
            callback(s);
        }
    }
    void run() {
        do {
            const auto f = find();
            if (f.pad != SonyPad::none) session(f);
            std::lock_guard lock(mutex);
            status.has_gyro = false;
            last = 0;
            if (f.pad == SonyPad::none) { status.message.clear(); status.name.clear(); }
        } while (WaitForSingleObject(stop, 1500) == WAIT_TIMEOUT);
    }
};
PlayStation::PlayStation() : p_(std::make_unique<Impl>()) {}
PlayStation::~PlayStation() { stop(); }
bool PlayStation::start(std::function<void(const Sample&)> callback) {
    if (!callback || p_->worker.joinable()) return false;
    p_->callback = std::move(callback);
    p_->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!p_->stop) return false;
    p_->worker = std::thread([p = p_.get()] { p->run(); });
    return true;
}
void PlayStation::stop() {
    if (p_->stop) SetEvent(p_->stop);
    if (p_->worker.joinable()) p_->worker.join();
    if (p_->stop) CloseHandle(p_->stop);
    p_->stop = nullptr;
}
HardwareStatus PlayStation::status() const {
    std::lock_guard lock(p_->mutex);
    auto s = p_->status;
    if (!p_->last || now_ns() - p_->last > 250'000'000) s.has_gyro = false;
    return s;
}
}
