// GPS turns you can feel on the DualSense, for GTA VI 1.0.2.1 through VISE.
#include "pad.hpp"
#include "route.hpp"
#include <windows.h>
#include <objbase.h>
#include <vise_game.hpp>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
namespace {
namespace N = vise::natives;
struct Session {
    const vise_host_api_v1* host;
    vise::game::NativeInvoker inv;
    vise_handle_t tick{};
    double strength = .5, early_seconds = 5;
    int style = gps::fine, ini_style = gps::fine, test = 0; double ini_strength = .5; bool known = false;
    gps::Indicator indicator;
    std::vector<gps::Point> route;
    int slot = -1, count = 0, from = 0, lines = 0;
    uint64_t at = 0;
    gps::Turn turn; double speed = 0;
    std::mutex mutex; std::condition_variable wake; std::vector<float> next; bool stop = false; std::thread player;

    explicit Session(const vise_host_api_v1* h) : host(h), inv(h) {
        wchar_t self[2048]{}; HMODULE module{};
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&gps::play), &module);
        GetModuleFileNameW(module, self, 2048);
        const auto ini = std::filesystem::path(self).replace_extension(L".ini").wstring();
        if (!std::filesystem::exists(ini)) {
            WritePrivateProfileStringW(L"gps", L"strength", L"50", ini.c_str()); // 0 to 100; 50 a full plain wave, 100 the hardest
            WritePrivateProfileStringW(L"gps", L"style", L"5", ini.c_str()); // 0 off; 1 to 9 as in the README
            WritePrivateProfileStringW(L"gps", L"early_seconds", L"5", ini.c_str());
        }
        ini_style = int(GetPrivateProfileIntW(L"gps", L"style", 5, ini.c_str())) - 1;
        ini_strength = std::clamp(int(GetPrivateProfileIntW(L"gps", L"strength", 50, ini.c_str())), 0, 100) / 100.;
        early_seconds = std::clamp(int(GetPrivateProfileIntW(L"gps", L"early_seconds", 5, ini.c_str())), 2, 10);
        player = std::thread([this] { run(); });
    }
    ~Session() {
        if (host->unregister_tick) host->unregister_tick(host->ctx, tick);
        { std::lock_guard lock(mutex); stop = true; }
        wake.notify_all(); player.join();
    }
    void log(const std::string& s) { if (lines++ < 600) { const auto t = "[dualsense-gps] " + s; host->log(host->ctx, VISE_LOG_INFO, {t.data(), t.size()}); } }
    void run() {
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        std::unique_lock lock(mutex);
        while (!stop) {
            wake.wait(lock, [&] { return stop || !next.empty(); });
            if (stop) break;
            auto sound = std::move(next); next.clear();
            lock.unlock(); const auto result = gps::play(sound); lock.lock();
            if (result != "played") log(result);
        }
        lock.unlock();
        if (com) CoUninitialize();
    }
    // The host's menu, if it has one, says it through the process's environment; else the ini.
    static int asked(const char* name, int otherwise) { char v[16]{}; const auto n = GetEnvironmentVariableA(name, v, sizeof(v)); return n && n < sizeof(v) ? std::atoi(v) : otherwise; }
    void settings() {
        const int s = asked("DUALSENSE_GPS_STYLE", ini_style + 1) - 1; const double k = std::clamp(asked("DUALSENSE_GPS_STRENGTH", int(ini_strength * 100 + .5)), 0, 100) / 100.;
        const int t = asked("DUALSENSE_GPS_TEST", test); // a new number: felt once more, as chosen
        if (known && s == style && k == strength && t == test) return;
        const bool tested = known && t != test;
        style = s; strength = k; test = t;
        log(std::string(tested ? "test: " : "") + "style " + std::to_string(s + 1) + ", strength " + std::to_string(int(k * 100 + .5)));
        if (known && (s >= 0 || tested)) {
            const int felt = style < 0 ? gps::fine : style; // chosen just now: felt at once, left and then right
            auto l = gps::feel(gps::pattern(felt, true), true, k, 2); const auto r = gps::feel(gps::pattern(felt, false), false, k, 2);
            l.resize(l.size() + 4 * 24000); l.insert(l.end(), r.begin(), r.end());
            { std::lock_guard lock(mutex); next = std::move(l); } wake.notify_all();
        }
        known = true;
    }
    int number(uint64_t hash, int slot_) { return inv.try_call<int32_t>(hash, slot_).value_or(0); }
    // The part of the route around the player: the whole may be thousands of points.
    bool read_route(gps::Point me) {
        int use = -1, points = 0;
        for (int s = 0; s < 3 && use < 0; s++) if (inv.try_call<bool>(N::PATH::_GET_RENDER_ROUTE_IN_GPS_SLOT, int32_t(s)).value_or(false) && (points = number(N::PATH::_GET_POINTS_COUNT_OF_ROUTE_IN_GPS_SLOT, s)) > 1) use = s;
        if (use < 0) { if (slot >= 0) log("no route"); slot = -1; route.clear(); return false; }
        if (use != slot || points != count) from = 0;
        const bool fresh = use != slot; slot = use; count = points;
        for (int attempt = 0; attempt < 2; attempt++) {
            route.clear();
            for (int i = from; i < count && int(route.size()) < (from ? 300 : 1500); i++) {
                alignas(16) float p[4]{}; alignas(16) int32_t index[4]{i};
                if (!inv.try_call<bool>(N::PATH::_GET_POINT_OF_ROUTE_IN_GPS_SLOT, int32_t(slot), uint64_t(uintptr_t(index)), uint64_t(uintptr_t(p))).value_or(false)) break;
                route.push_back({p[0], p[1], p[2]});
            }
            const auto place = gps::nearest(route, me);
            if (fresh && !attempt && route.size() > 1) { char t[200]; std::snprintf(t, sizeof(t), "route in slot %d: %d points, %zu read, %.1f m from it, first %.0f,%.0f, you %.0f,%.0f", slot, count, route.size(), place.off, route[0].x, route[0].y, me.x, me.y); log(t); }
            if (place.off < 40) { from = std::max(0, from + int(place.segment) - 4); return true; }
            if (!from) break;
            from = 0;
        }
        return false;
    }
    void update() {
        const uint64_t now = GetTickCount64();
        if (now - at >= 150) { at = now; settings(); const auto ahead = look(); indicator.see(ahead, speed, early_seconds, now); }
        if (style < 0) return;
        const auto blink = indicator.tick(now, gps::pattern(style, true).period);
        if (!blink.on) return;
        { std::lock_guard lock(mutex); next = gps::feel(gps::pattern(style, blink.left), blink.left, strength * (.8 + .2 * blink.closeness)); }
        wake.notify_all();
        if (!blink.first) return;
        char t[200]; std::snprintf(t, sizeof(t), "%s: %.0f m ahead, %.0f degrees, %.0f km/h", blink.left ? "LEFT" : "RIGHT", turn.distance, std::abs(turn.angle), speed * 3.6); log(t);
    }
    gps::Turn look() {
        turn = {};
        const auto ped = vise::game::Player(host).ped_handle();
        if (!ped.valid() || !inv.try_call<bool>(N::PED::IS_PED_IN_ANY_VEHICLE, ped, false, false, false).value_or(false)) return {};
        const auto here = inv.try_call<vise::Vec3>(N::ENTITY::GET_ENTITY_COORDS, ped, true);
        if (!here) return {};
        const gps::Point me{here->x, here->y, here->z};
        if (!read_route(me)) return {};
        speed = inv.try_call<float>(N::ENTITY::GET_ENTITY_SPEED, ped).value_or(0.f);
        return turn = gps::next_turn(route, me);
    }
};
std::unique_ptr<Session> session;
void VISE_CALL tick(void* p, double) { try { static_cast<Session*>(p)->update(); } catch (...) {} }
}
VISE_PLUGIN_ENTRY(const vise_host_api_v1* h, vise_plugin_info_v1* info) {
    if (!vise_host_compatible(h)) return VISE_ERR_ABI_MISMATCH;
    if (!info || !h->log || !h->register_tick || !h->unregister_tick || !h->target_image || !h->invoke_native) return VISE_ERR_INVALID_ARG;
    if (session) return VISE_ERR_ALREADY_REGISTERED;
    vise_target_image_info_v1 image{}; image.size = sizeof(image);
    if (h->target_image(h->ctx, &image) != VISE_OK || image.coff_timestamp != 0x6af783d4) return VISE_ERR_NOT_SUPPORTED;
    try {
        auto s = std::make_unique<Session>(h);
        if (const auto rc = h->register_tick(h->ctx, tick, s.get(), &s->tick); rc != VISE_OK) return rc;
        s->log("ready: blinks on the side of the turn until it is taken");
        vise::fill_info(info, "dualsense-gps", MODS_VERSION, "mathpmelo");
        session = std::move(s);
        return VISE_OK;
    } catch (...) { return VISE_ERR_INTERNAL; }
}
VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* h) { if (session && h == session->host) session.reset(); }
