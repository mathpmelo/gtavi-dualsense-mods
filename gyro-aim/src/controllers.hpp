#pragma once
#include "playstation.hpp"
#include "sdl_pads.hpp"
#include <array>
#include <mutex>
namespace gyro {
// The controller in use aims: press any button on another one to change over.
class ControllerChoice {
    int current = -1;
    uint64_t last = 0;
public:
    bool take(int source, const Sample& s) {
        if (current != source && (current < 0 || s.timestamp_ns - last > 1'000'000'000 || s.controls.any())) current = source;
        if (current != source) return false;
        last = s.timestamp_ns;
        return true;
    }
    int now() const { return current; }
};
class Controllers {
    Hardware g7;
    PlayStation sony;
    SdlPads sdl;
    mutable std::mutex mutex;
    ControllerChoice choice;
    Controls held;
    uint64_t held_at = 0, changes = 0;
    std::function<void(const Sample&)> callback;
    void sample(int source, const Sample& s) {
        {
            std::lock_guard lock(mutex);
            const int before = choice.now();
            if (!choice.take(source, s)) return;
            changes += before != choice.now();
            held = s.controls;
            held_at = s.timestamp_ns;
        }
        callback(s);
    }
public:
    ~Controllers() { stop(); }
    bool start(std::function<void(const Sample&)> f) {
        callback = std::move(f);
        const bool ok = g7.start([this](const Sample& s) { sample(0, s); });
        sony.start([this](const Sample& s) { sample(1, s); });
        sdl.start([this](const Sample& s) { sample(2, s); });
        return ok;
    }
    void stop() { g7.stop(); sony.stop(); sdl.stop(); }
    void allow_mode_switch(bool allowed) { g7.allow_mode_switch(allowed); }
    // Nothing counts as pressed once its controller has gone quiet.
    Controls controls(uint64_t now) const {
        std::lock_guard lock(mutex);
        return held_at && now < held_at + 500'000'000 ? held : Controls{};
    }
    HardwareStatus status() const {
        const std::array<HardwareStatus, 3> all{g7.status(), sony.status(), sdl.status()};
        int use;
        uint64_t changed;
        { std::lock_guard lock(mutex); use = choice.now(); changed = changes; }
        if (use < 0 || !all[use].has_gyro) {
            use = 0;
            for (int i = 1; i < 3; i++) if (!all[i].name.empty()) use = i;
            for (int i = 0; i < 3; i++) if (all[i].has_gyro) use = i;
        }
        auto s = all[use];
        s.generation = all[0].generation + all[1].generation + all[2].generation + changed;
        s.mode_switches = all[0].mode_switches;
        return s;
    }
};
}
