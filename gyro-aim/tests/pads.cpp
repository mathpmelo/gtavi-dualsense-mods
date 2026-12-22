// pads.exe                     reports of every PlayStation kind, calibration, Quick Setup, change-over
// pads.exe <SDL3.dll> [shared]  a virtual controller with a gyro, through the real SDL; "shared": SDL was
//                               started by someone else with its events off, as VODKA does
// pads.exe watch [SDL3.dll]     the controllers connected now, for 20 seconds
#include "controllers.hpp"
#include "flow.hpp"
#include "motion.hpp"
#include "quick_setup.hpp"
#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
using namespace gyro;
static int failed = 0;
static void check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", what); failed += !ok; }
static bool close_to(double a, double b, double e) { return std::abs(a - b) <= e; }
static void put(uint8_t* p, int v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
constexpr double rad = 3.14159265358979 / 180;

static void sony() {
    // Where the body of the report starts for each kind of connection.
    struct Kind { SonyPad pad; uint8_t id; int size, start; const char* name; } kinds[]{
        {SonyPad::dualsense, 0x01, 64, 1, "DualSense by cable"}, {SonyPad::dualsense, 0x31, 78, 2, "DualSense by Bluetooth"},
        {SonyPad::dualshock4, 0x01, 64, 1, "DualShock 4 by cable"}, {SonyPad::dualshock4, 0x11, 547, 3, "DualShock 4 by Bluetooth"}};
    for (auto& k : kinds) {
        uint8_t r[600]{};
        r[0] = k.id;
        uint8_t* c = r + k.start;
        const bool five = k.pad == SonyPad::dualsense;
        c[five ? 4 : 7] = 255;             // L2
        c[five ? 7 : 4] = 0x20 | 2;        // cross, d-pad right
        c[five ? 8 : 5] = 0x02;            // R1
        uint8_t* g = c + (five ? 15 : 12);
        put(g, 1638); put(g + 2, -1638); put(g + 4, 819); put(g + 8, 8192); // 100, -100, 50 deg/s, 1 g up
        if (five) put(c + 27, 3000); else put(c + 9, 300);
        Sample s; s.timestamp_ns = 5;
        uint32_t ticks = 0;
        const bool ok = decode_sony(k.pad, r, k.size, {}, s, ticks);
        check(ok && close_to(s.gyro[0] / rad, 100, .1) && close_to(s.gyro[1] / rad, -100, .1) && close_to(s.gyro[2] / rad, 50, .1) && close_to(s.accel[1], 9.80665, .01)
            && s.controls.left_trigger == 1 && s.controls.accept && s.controls.right && s.controls.rb && !s.controls.lb && !s.controls.back && ticks == (five ? 3000u : 300u) && s.timestamp_ns == 5, k.name);
        uint8_t* f = c + (five ? 32 : 34); if (!five) c[32] = 1;
        auto touching = [&](uint8_t one, uint8_t two) { f[0] = one; f[4] = two; return decode_sony(k.pad, r, k.size, {}, s, ticks) && s.controls.touching && !s.controls.touchpad; };
        check(!touching(0x80, 0x80) && touching(0x05, 0x80) && touching(0x85, 0x06), "a finger on the touchpad, without a press");
    }
    uint8_t short_report[78]{0x01};
    Sample s; uint32_t t;
    check(!decode_sony(SonyPad::dualsense, short_report, 78, {}, s, t), "the short Bluetooth report has no motion");
    uint8_t adapter[64]{0x01}; adapter[31] = 4;
    check(!decode_sony(SonyPad::dualshock4, adapter, 64, {}, s, t), "an empty USB adapter is no controller");
    // Calibration: 540 deg/s gave 8847 counts, 1 g gave 8192 around a zero of 100.
    for (bool paired : {true, false}) {
        uint8_t f[64]{};
        for (int i = 0; i < 3; i++) { put(f + (paired ? 7 + 4 * i : 7 + 2 * i), 8847); put(f + (paired ? 9 + 4 * i : 13 + 2 * i), -8847); put(f + 23 + 4 * i, 8292); put(f + 25 + 4 * i, -8092); }
        put(f + 19, 540); put(f + 21, 540);
        const auto c = sony_calibration(f, 64, paired);
        check(close_to(c.gyro[0] * 8847, 540, .5) && close_to(c.gyro[2] * 8847, 540, .5) && close_to(c.accel[1] * 8192, 1, 1e-6) && close_to(c.accel_zero[1], 100, 1e-6), paired ? "factory calibration" : "factory calibration, wired DualShock 4");
    }
    uint8_t zeros[64]{};
    check(close_to(sony_calibration(zeros, 64, true).gyro[0], 1 / 16.384, 1e-9), "a copy without calibration uses the normal scale");
    check(sony_pad(0x054c, 0x0ce6) == SonyPad::dualsense && sony_pad(0x054c, 0x0268) == SonyPad::none && sony_pad(0x3537, 0x0ce6) == SonyPad::none, "only known controllers");
}
static void clocks() {
    // 250 reports a second that Windows delivers in bunches: the times come out evenly again.
    SensorClock c; double worst = 0, before = 0;
    for (int i = 0; i < 2000; i++) {
        const double measured = 1e9 + i * 4e6, arrival = 5e9 + i * 4e6 + (i % 5) * 1.5e6;
        const double at = double(c.stamp(uint64_t(arrival), uint64_t(measured), 0));
        if (i > 1000) worst = std::max(worst, std::abs(at - before - 4e6));
        before = at;
    }
    check(worst < 2e5, "250 Hz controller clock: even steps");
    SensorClock plain; const auto a = plain.stamp(1000000, 0, 0), b = plain.stamp(1000000, 0, 0);
    check(b > a, "no clock at all: arrival, never backwards");
}
static void setup() {
    // Every way the sensor can be built in, every way to look right.
    bool good = true;
    for (int way = 0; way < 3; way++) for (int up : {1, -1}) for (int turn_sign : {1, -1}) for (int roll_sign : {1, -1}) {
        Settings c; QuickSetup q; q.begin();
        q.sample(true, 0, 0, 0, .01, c); good &= q.step() == QuickSetup::Still;
        q.sample(false, 0, 0, 0, .01, c); good &= q.step() == QuickSetup::HoldUp;
        q.sample(false, 900, 0, 0, .1, c); good &= q.step() == QuickSetup::HoldUp; // picking it up means nothing
        q.accept();
        for (int i = 0; i < 100 && q.step() == QuickSetup::Up; i++) q.sample(false, 40. * up, 1, 1, .01, c);
        q.accept();
        const double turn = way == 1 ? 0 : 30. * turn_sign, roll = way == 2 ? 0 : 30. * roll_sign;
        for (int i = 0; i < 100 && q.step() == QuickSetup::Right; i++) q.sample(false, 1, turn, roll, .01, c);
        good &= q.step() == QuickSetup::Done && int(c[Sideways]) == way;
        // The same hand movement must now aim up and right (pitch +, yaw -), for each part used.
        good &= up * (c[InvertY] ? -1 : 1) > 0;
        if (way != 1) good &= turn_sign * (c[InvertX] ? -1 : 1) < 0;
        if (way != 2) good &= roll_sign * (c[InvertRoll] ? -1 : 1) * (c[InvertX] ? -1 : 1) < 0;
        q.accept(); good &= !q.running();
    }
    check(good, "Quick Setup: 24 cases");
    ControllerChoice choice; Sample s; s.timestamp_ns = 1'000'000'000;
    check(choice.take(1, s) && !choice.take(0, s), "a controller lying on the desk does not take over");
    s.controls.rb = true; check(choice.take(0, s), "a button press does");
    s.controls = {}; check(!choice.take(1, s), "and then it stays");
    s.timestamp_ns += 2'000'000'000; check(choice.take(1, s), "until it has gone quiet");
    const auto file = std::filesystem::temp_directory_path() / "gyro-aim-test.ini";
    Settings a, b; a.bias_for = 0x054c0ce6; a.bias = {1, 2, 3}; a.set(Overall, 4); a.save(file); b.load(file); std::filesystem::remove(file);
    check(b.bias_for == 0x054c0ce6 && b.bias[2] == 3 && b[Overall] == 4, "drift is kept per controller");
}
// SDL's own declarations for a virtual controller (SDL_joystick.h).
struct SensorDesc { int type; float rate; };
struct VirtualDesc {
    uint32_t version; uint16_t type, padding, vendor, product, naxes, nbuttons, nballs, nhats, ntouchpads, nsensors, padding2[2];
    uint32_t button_mask, axis_mask; const char* name; const void* touchpads; const SensorDesc* sensors; void* userdata;
    void* Update; void* SetPlayerIndex; void* Rumble; void* RumbleTriggers; void* SetLED; void* SendEffect; bool(__cdecl* SetSensorsEnabled)(void*, bool); void* Cleanup;
};
static int sdl(const wchar_t* path, bool shared) {
    HMODULE m = LoadLibraryW(path);
    if (!m) { std::puts("FAIL no SDL3.dll"); return 1; }
    auto get = [&](auto& f, const char* n) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(GetProcAddress(m, n)); };
    bool(__cdecl * init)(uint32_t); uint32_t(__cdecl * was)(uint32_t); void(__cdecl * ready)(); void(__cdecl * events)(bool); void(__cdecl * jevents)(bool); void(__cdecl * update)(); uint32_t(__cdecl * attach)(const VirtualDesc*); bool(__cdecl * detach)(uint32_t);
    void*(__cdecl * open)(uint32_t); bool(__cdecl * axis)(void*, int, int16_t); bool(__cdecl * button)(void*, int, bool); bool(__cdecl * sensor)(void*, int, uint64_t, const float*, int); const char*(__cdecl * error)(); bool(__cdecl * hint)(const char*, const char*);
    get(init, "SDL_Init"); get(was, "SDL_WasInit"); get(ready, "SDL_SetMainReady"); get(events, "SDL_SetGamepadEventsEnabled"); get(jevents, "SDL_SetJoystickEventsEnabled"); get(update, "SDL_UpdateGamepads"); get(attach, "SDL_AttachVirtualJoystick"); get(detach, "SDL_DetachVirtualJoystick");
    get(open, "SDL_OpenJoystick"); get(axis, "SDL_SetJoystickVirtualAxis"); get(button, "SDL_SetJoystickVirtualButton"); get(sensor, "SDL_SendJoystickVirtualSensorData"); get(error, "SDL_GetError"); get(hint, "SDL_SetHint");
    if (shared) { ready(); hint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1"); init(0x2000); jevents(false); events(false); }
    std::atomic<int> samples{0}, wrong{0}; std::atomic<bool> trigger{false}, accept{false}; std::atomic<int> sensor_on{0};
    SdlPads pads;
    pads.start([&](const Sample& s) {
        samples++;
        trigger = s.controls.left_trigger > .9f; accept = s.controls.accept;
        wrong += !(close_to(s.gyro[1], .5, 1e-5) && close_to(s.accel[1], 9.8, .01) && s.id == 0x057e2009u && s.sensor_ns);
    }, 500);
    for (int i = 0; i < 100 && !was(0x2000); i++) Sleep(50);
    Sleep(300);
    const SensorDesc sensors[]{{1, 250}, {2, 250}};
    VirtualDesc d{}; d.version = sizeof(d); d.type = 1; d.vendor = 0x057e; d.product = 0x2009; d.naxes = 6; d.nbuttons = 21; d.nsensors = 2; d.name = "Virtual Pro Controller"; d.sensors = sensors; d.userdata = &sensor_on;
    d.button_mask = (1u << 21) - 1; d.axis_mask = 63; d.SetSensorsEnabled = [](void* u, bool on) { *static_cast<std::atomic<int>*>(u) += on ? 1 : 0; return true; };
    const auto id = attach(&d);
    if (!id) { std::printf("FAIL attach: %s\n", error()); return 1; }
    void* joystick = open(id);
    Sleep(1500);
    const float turn[]{0, .5f, 0}, gravity[]{0, 9.8f, 0};
    for (int i = 0; i < 250; i++) {
        const uint64_t at = 1'000'000'000ull + i * 4'000'000ull;
        axis(joystick, 4, 32767); button(joystick, 0, true);
        sensor(joystick, 1, at, gravity, 3); sensor(joystick, 2, at, turn, 3);
        if (shared) update();
        Sleep(4);
    }
    const auto s = pads.status();
    std::printf("samples %d wrong %d, '%s' gyro=%d\n", samples.load(), wrong.load(), s.message.c_str(), s.has_gyro);
    check(sensor_on > 0, "the gyro is switched on");
    check(samples > 200 && wrong <= 1, "motion and gravity arrive");
    check(trigger && accept, "with the buttons of that moment");
    detach(id); if (shared) update(); Sleep(1500); if (shared) update(); Sleep(1200);
    check(pads.status().name.empty(), "unplugging is noticed");
    pads.stop();
    check(true, "stopped cleanly");
    return failed;
}
static int watch(const wchar_t* dll) {
    if (dll) LoadLibraryW(dll);
    Controllers c; std::atomic<int> n{0}; std::atomic<double> yaw{0};
    c.start([&](const Sample& s) { n++; yaw = s.gyro[1] / rad; });
    for (int i = 0; i < 20; i++) { Sleep(1000); const auto s = c.status(); std::printf("%04x:%04x %s | %d reports, yaw %.2f deg/s\n", s.vendor, s.product, s.message.c_str(), n.exchange(0), yaw.load()); }
    return 0;
}
int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && !wcscmp(argv[1], L"watch")) return watch(argc > 2 ? argv[2] : nullptr);
    if (argc > 1) return sdl(argv[1], argc > 2);
    sony(); clocks(); setup();
    return failed;
}
