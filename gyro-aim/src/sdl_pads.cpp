#include "sdl_pads.hpp"
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <type_traits>
#include <vector>
namespace gyro {
namespace {
uint64_t now_ns() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
// The few SDL 3 declarations needed (SDL_events.h, SDL_gamepad.h, SDL_sensor.h).
constexpr uint32_t init_gamepad = 0x2000, sensor_update = 0x659;
enum { accel_main = 1, gyro_main = 2, accel_left = 3, gyro_left = 4, accel_right = 5, gyro_right = 6 };
struct SensorEvent { uint32_t type, reserved; uint64_t timestamp; uint32_t which; int32_t sensor; float data[3]; uint64_t sensor_timestamp; };
static_assert(offsetof(SensorEvent, data) == 24 && offsetof(SensorEvent, sensor_timestamp) == 40);
using Watch = bool(__cdecl*)(void*, SensorEvent*);
struct Api {
    uint32_t(__cdecl* SDL_WasInit)(uint32_t);
    bool(__cdecl* SDL_Init)(uint32_t);
    void(__cdecl* SDL_QuitSubSystem)(uint32_t);
    void(__cdecl* SDL_SetMainReady)();
    bool(__cdecl* SDL_SetHint)(const char*, const char*);
    void(__cdecl* SDL_UpdateGamepads)();
    uint32_t*(__cdecl* SDL_GetGamepads)(int*);
    void(__cdecl* SDL_free)(void*);
    void*(__cdecl* SDL_OpenGamepad)(uint32_t);
    void(__cdecl* SDL_CloseGamepad)(void*);
    void*(__cdecl* SDL_GetGamepadFromID)(uint32_t);
    const char*(__cdecl* SDL_GetGamepadName)(void*);
    uint16_t(__cdecl* SDL_GetGamepadVendor)(void*);
    uint16_t(__cdecl* SDL_GetGamepadProduct)(void*);
    bool(__cdecl* SDL_GamepadHasSensor)(void*, int);
    bool(__cdecl* SDL_SetGamepadSensorEnabled)(void*, int, bool);
    int16_t(__cdecl* SDL_GetGamepadAxis)(void*, int);
    bool(__cdecl* SDL_GetGamepadButton)(void*, int);
    void(__cdecl* SDL_SetEventEnabled)(uint32_t, bool);
    void(__cdecl* SDL_FlushEvent)(uint32_t);
    bool(__cdecl* SDL_AddEventWatch)(Watch, void*);
    void(__cdecl* SDL_RemoveEventWatch)(Watch, void*);
    bool load(HMODULE m) {
        bool ok = true;
        auto get = [&](auto& f, const char* name) {
            f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(GetProcAddress(m, name));
            ok &= f != nullptr;
        };
#define GET(name) get(name, #name)
        GET(SDL_WasInit); GET(SDL_Init); GET(SDL_QuitSubSystem); GET(SDL_SetMainReady); GET(SDL_SetHint); GET(SDL_UpdateGamepads);
        GET(SDL_GetGamepads); GET(SDL_free); GET(SDL_OpenGamepad); GET(SDL_CloseGamepad); GET(SDL_GetGamepadFromID); GET(SDL_GetGamepadName);
        GET(SDL_GetGamepadVendor); GET(SDL_GetGamepadProduct); GET(SDL_GamepadHasSensor); GET(SDL_SetGamepadSensorEnabled);
        GET(SDL_GetGamepadAxis); GET(SDL_GetGamepadButton); GET(SDL_SetEventEnabled); GET(SDL_FlushEvent); GET(SDL_AddEventWatch); GET(SDL_RemoveEventWatch);
#undef GET
        return ok;
    }
};
}
struct SdlPads::Impl {
    struct Pad {
        void* gamepad = nullptr;
        int gyro = 0, accel = 0; // SDL's sensor numbers, 0 = none
        uint16_t vendor = 0, product = 0;
        std::string name;
        float gravity[3]{};
        bool has_gravity = false;
        uint64_t last = 0, asked = 0;
    };
    std::function<void(const Sample&)> callback;
    std::thread worker;
    HANDLE stop = nullptr;
    unsigned patience = 0;
    Api api{};
    // Never held while calling SDL: SDL calls event() from inside its own lock.
    mutable std::mutex mutex;
    std::map<uint32_t, Pad> pads; // those without a gyro have gyro = 0
    uint32_t current = 0;
    HardwareStatus status;
    uint64_t last = 0;

    // Runs on whichever thread updates SDL.
    static bool __cdecl watch(void* p, SensorEvent* e) {
        if (e->type == sensor_update) static_cast<Impl*>(p)->event(*e);
        return true;
    }
    void event(const SensorEvent& e) {
        void* gamepad = api.SDL_GetGamepadFromID(e.which);
        Sample s;
        {
            std::lock_guard lock(mutex);
            const auto it = pads.find(e.which);
            if (it == pads.end() || !gamepad || !it->second.gyro) return;
            auto& pad = it->second;
            if (e.sensor == pad.accel) { std::copy(e.data, e.data + 3, pad.gravity); pad.has_gravity = true; return; }
            if (e.sensor != pad.gyro) return;
            s.timestamp_ns = pad.last = now_ns();
            s.sensor_ns = e.sensor_timestamp;
            s.period_ns = 0;
            s.id = uint32_t(pad.vendor) << 16 | pad.product;
            for (int i = 0; i < 3; i++) { s.gyro[i] = e.data[i]; s.accel[i] = pad.gravity[i]; }
            s.accel_valid = pad.has_gravity;
        }
        auto down = [&](int b) { return api.SDL_GetGamepadButton(gamepad, b); };
        auto& c = s.controls;
        c.connected = true;
        c.left_trigger = std::max<int>(0, api.SDL_GetGamepadAxis(gamepad, 4)) / 32767.f;
        c.right_trigger = std::max<int>(0, api.SDL_GetGamepadAxis(gamepad, 5)) / 32767.f;
        c.accept = down(0); c.back = down(1); c.calibrate = down(2); c.defaults = down(3); // south, east, west, north
        c.share = down(4) || down(15); c.menu = down(6); c.left_stick = down(7); c.right_stick = down(8);
        c.lb = down(9); c.rb = down(10); c.up = down(11); c.down = down(12); c.left = down(13); c.right = down(14);
        c.r4 = down(16); c.l4 = down(17); c.r5 = down(18); c.l5 = down(19); c.touchpad = c.touching = down(20);
        {
            // Several with a gyro: the one in use.
            std::lock_guard lock(mutex);
            const auto it = pads.find(e.which), using_now = pads.find(current);
            if (it == pads.end()) return;
            if (current != e.which) {
                if (using_now != pads.end() && s.timestamp_ns - using_now->second.last < 1'000'000'000 && !c.any()) return;
                current = e.which;
                ++status.generation;
            }
            status.vendor = it->second.vendor;
            status.product = it->second.product;
            status.name = it->second.name;
            status.message = status.name + ": receiving gyro data";
            status.has_gyro = true;
            ++status.samples;
            last = s.timestamp_ns;
        }
        callback(s);
    }
    void enable(uint32_t id, const Pad& pad, bool again) {
        { std::lock_guard lock(mutex); if (auto it = pads.find(id); it != pads.end()) it->second.asked = now_ns(); }
        for (int sensor : {pad.gyro, pad.accel}) {
            if (!sensor) continue;
            if (again) api.SDL_SetGamepadSensorEnabled(pad.gamepad, sensor, false);
            api.SDL_SetGamepadSensorEnabled(pad.gamepad, sensor, true);
        }
    }
    Pad open(uint32_t id) {
        Pad pad;
        pad.gamepad = api.SDL_OpenGamepad(id);
        if (!pad.gamepad) return pad;
        auto pick = [&](int gyro, int accel) {
            if (pad.gyro || !api.SDL_GamepadHasSensor(pad.gamepad, gyro)) return;
            pad.gyro = gyro;
            pad.accel = api.SDL_GamepadHasSensor(pad.gamepad, accel) ? accel : 0;
        };
        // A pair of Joy-Cons has one in each hand; the right one aims.
        pick(gyro_main, accel_main);
        pick(gyro_right, accel_right);
        pick(gyro_left, accel_left);
        pad.vendor = api.SDL_GetGamepadVendor(pad.gamepad);
        pad.product = api.SDL_GetGamepadProduct(pad.gamepad);
        if (pad.vendor == 0x054c) pad.gyro = 0; // Sony's are read directly
        const char* name = api.SDL_GetGamepadName(pad.gamepad);
        pad.name = name && *name ? name : "Controller";
        return pad;
    }
    void look() {
        int count = 0;
        uint32_t* list = api.SDL_GetGamepads(&count);
        const std::set<uint32_t> present = list ? std::set<uint32_t>(list, list + count) : std::set<uint32_t>{};
        if (list) api.SDL_free(list);
        std::vector<void*> gone;
        std::map<uint32_t, Pad> known;
        {
            std::lock_guard lock(mutex);
            for (auto it = pads.begin(); it != pads.end();) {
                if (present.count(it->first)) { ++it; continue; }
                gone.push_back(it->second.gamepad);
                it = pads.erase(it);
            }
            known = pads;
            if (std::none_of(pads.begin(), pads.end(), [](auto& p) { return p.second.gyro != 0; })) { status.message.clear(); status.name.clear(); status.has_gyro = false; }
        }
        for (void* g : gone) if (g) api.SDL_CloseGamepad(g);
        const auto now = now_ns();
        for (auto id : present) {
            if (const auto it = known.find(id); it != known.end()) {
                // Another user of the same controller may have switched the sensor off again.
                const auto& p = it->second;
                if (p.gyro && now - std::min(now, std::max(p.last, p.asked)) > 3'000'000'000) enable(id, p, true);
                continue;
            }
            const Pad pad = open(id);
            { std::lock_guard lock(mutex); pads[id] = pad; }
            if (pad.gyro) enable(id, pad, false);
        }
    }
    void run() {
        auto wait = [&](DWORD ms) { return WaitForSingleObject(stop, ms) == WAIT_OBJECT_0; };
        HMODULE module = nullptr;
        bool own = false;
        for (unsigned waited = 0;; waited += 250) {
            module = GetModuleHandleW(L"SDL3.dll");
            const auto was = module ? reinterpret_cast<uint32_t(__cdecl*)(uint32_t)>(GetProcAddress(module, "SDL_WasInit")) : nullptr;
            if (was && was(init_gamepad)) break;
            if (waited >= patience) { own = true; break; } // nobody started SDL: do it here
            if (wait(250)) return;
        }
        if (!module) {
            HMODULE self = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&now_ns), &self);
            wchar_t path[2048]{};
            GetModuleFileNameW(self, path, 2048);
            module = LoadLibraryW((std::filesystem::path(path).parent_path() / L"gyro-aim" / L"SDL3.dll").c_str());
        }
        if (!module || !api.load(module)) return;
        if (own) {
            api.SDL_SetMainReady();
            for (auto hint : {"SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "SDL_NO_SIGNAL_HANDLERS"}) api.SDL_SetHint(hint, "1");
            // Only controllers SDL reads by itself: Xbox pads are the game's business.
            for (auto hint : {"SDL_TIMER_RESOLUTION", "SDL_JOYSTICK_HIDAPI_PS4", "SDL_JOYSTICK_HIDAPI_PS5", "SDL_JOYSTICK_HIDAPI_XBOX",
                     "SDL_JOYSTICK_RAWINPUT", "SDL_JOYSTICK_WGI", "SDL_JOYSTICK_GAMEINPUT", "SDL_JOYSTICK_DIRECTINPUT", "SDL_XINPUT_ENABLED"}) api.SDL_SetHint(hint, "0");
            if (!api.SDL_Init(init_gamepad)) return;
        }
        api.SDL_AddEventWatch(watch, this);
        api.SDL_SetEventEnabled(sensor_update, true); // VODKA switches controller events off
        for (ULONGLONG next = 0; !wait(own ? 4 : 50);) {
            if (own) api.SDL_UpdateGamepads();
            api.SDL_FlushEvent(sensor_update); // the watch has seen them, nobody else reads the queue
            if (GetTickCount64() >= next) { look(); next = GetTickCount64() + 1000; }
        }
        api.SDL_RemoveEventWatch(watch, this);
        api.SDL_SetEventEnabled(sensor_update, false);
        api.SDL_FlushEvent(sensor_update);
        std::map<uint32_t, Pad> left;
        { std::lock_guard lock(mutex); left.swap(pads); }
        for (auto& [id, pad] : left) if (pad.gamepad) api.SDL_CloseGamepad(pad.gamepad);
        if (own) api.SDL_QuitSubSystem(init_gamepad);
    }
};
SdlPads::SdlPads() : p_(std::make_unique<Impl>()) {}
SdlPads::~SdlPads() { stop(); }
bool SdlPads::start(std::function<void(const Sample&)> callback, unsigned patience_ms) {
    if (!callback || p_->worker.joinable()) return false;
    p_->callback = std::move(callback);
    p_->patience = patience_ms;
    p_->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!p_->stop) return false;
    p_->worker = std::thread([p = p_.get()] { p->run(); });
    return true;
}
void SdlPads::stop() {
    if (p_->stop) SetEvent(p_->stop);
    if (p_->worker.joinable()) p_->worker.join();
    if (p_->stop) CloseHandle(p_->stop);
    p_->stop = nullptr;
}
HardwareStatus SdlPads::status() const {
    std::lock_guard lock(p_->mutex);
    auto s = p_->status;
    if (!p_->last || now_ns() - p_->last > 250'000'000) s.has_gyro = false;
    return s;
}
}
