#include "controllers.hpp"
#include "controls.hpp"
#include "flow.hpp"
#include "gameplay.hpp"
#include "lock_break.hpp"
#include "motion.hpp"
#include "native_look.hpp"
#include "quick_setup.hpp"
#include "stuck_keys.hpp"
#include "ui.hpp"
#include <vise.hpp>
#include <windows.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>

namespace {
using namespace gyro;
uint64_t now_ns() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
template<class... A> std::string format(const char* f, A... a) {
    char b[700];
    std::snprintf(b, sizeof(b), f, a...);
    return b;
}
// Two threads: the sensor thread decides and submits on every report, so the gyro starts with the
// very report that shows LT down; the game tick only refreshes what the game knows.
struct Session {
    const vise_host_api_v1* host;
    vise_handle_t tick{};
    Controllers hardware;
    Ui ui;
    Gameplay gameplay;
    std::filesystem::path config;
    uint64_t generation = 0, last_report = 0;
    std::string last_message;

    std::mutex mutex; // everything below
    Settings settings;
    Motion motion;
    SensorClock clock;
    QuickSetup setup;
    uint32_t controller = 0;
    std::vector<BlockedAction> blocked; // game thread only
    bool blocked_known = false, was_owned = false;
    uint64_t keys_at = 0;
    int control_lines = 0;
    GameState game;
    uint64_t game_at = 0;
    bool active = false, dirty = false;
    Angles last_turn;
    uint64_t activations = 0, locks = 0, breaks = 0, previous_sample = 0;
    LockBreak lock_break;
    float speed_left = 1; // what the zoom leaves of the speed
    // Up and down after breaking free: what the hand did, what was sent, what the camera did.
    struct After { bool on = false; double hand = 0, sent = 0; float from = 0, to = 0, zoom = 1; uint64_t at = 0; int lines = 0; } after;
    double sent_yaw = 0, sent_pitch = 0; // since the current aim began, radians
    Freeze freeze;
    bool frozen = false;
    bool was_active = false, phone_aim = false, was_phone = false;
    uint64_t aim_at = 0, aim_updates = 0, aim_withheld = 0;
    int aim_lines = 0, wheel_lines = 0;
    native_look::FrameStats frames;
    bool free_aim = false, waiting = false, break_works = true;
    int saved_mode = -1;      // the override as it was before we set free aim

    explicit Session(const vise_host_api_v1* h) : host(h), gameplay(h) {
        HMODULE module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&now_ns), &module);
        wchar_t path[2048]{};
        GetModuleFileNameW(module, path, 2048);
        config = std::filesystem::path(path).parent_path() / L"gyro-aim.ini";
        if (!settings.load(config)) settings.save(config);
        motion.set_bias(settings.bias);
    }
    ~Session() {
        native_look::shutdown();
        if (tick.id) host->unregister_tick(host->ctx, tick);
        hardware.stop();
        ui.stop();
        if (free_aim) gameplay.set_targeting_mode(saved_mode);
        settings.bias = motion.bias();
        settings.save(config);
    }
    void log(vise_log_level_t level, const std::string& s) {
        const std::string m = "[gyro-aim] " + s;
        host->log(host->ctx, level, {m.c_str(), m.size()});
    }
    static bool ratchet(int choice, const Controls& c) {
        const bool held[]{false, c.share, c.right_stick, c.left_stick, c.l4, c.r4, c.l5, c.r5, c.touchpad};
        return held[choice];
    }
    static bool freeze_down(int choice, const Controls& c) {
        const bool held[]{false, c.left_trigger > 0.3f, c.left_stick, c.right_stick, c.touchpad, c.share};
        return held[choice];
    }
    // LT is the brake in a vehicle, so there only the game's own aiming state counts.
    bool is_aiming(float trigger) const { return game.aiming || (!game.vehicle && trigger >= settings[TriggerThreshold]); }
    bool held_back(const Controls& c) const {
        if (game.phone) return false;
        return !(game.driving ? driving_gyro(int(settings[Driving]), game.focus, c.touching, c.share) : aiming_gyro(int(settings[OnFoot]), game.focus, c.touching));
    }
    void sample(const Sample& s) {
        std::lock_guard lock(mutex);
        if (s.id != controller) {
            controller = s.id;
            clock = {};
            motion.reset();
            native_look::clear();
            // Every sensor drifts its own way: learn it again for another controller.
            if (settings.bias_for != s.id) { settings.bias_for = s.id; settings.bias = {}; motion.forget(); dirty = true; }
        }
        const uint64_t measured = clock.stamp(s.timestamp_ns, s.sensor_ns, s.period_ns);
        const MotionSample m{measured, {s.gyro[0], s.gyro[1], s.gyro[2]}, {s.accel[0], s.accel[1], s.accel[2]}, s.accel_valid};
        const auto turn = motion.process(m, settings, !active);
        const bool trigger_aim = is_aiming(s.controls.left_trigger);
        const double dt = std::clamp((s.timestamp_ns - previous_sample) * 1e-9, 0., 0.05);
        previous_sample = s.timestamp_ns;
        if (setup.running() && setup.sample(motion.calibrating(), motion.pitch_rate(), motion.turn_rate(), motion.roll_rate(), dt, settings)) dirty = true;
        const bool safe = game.safe && !setup.running() && !ui.paused_page() && s.timestamp_ns - game_at < 500'000'000 && !motion.calibrating()
            && !(game.locked_on && int(settings[LockOn]) == 2);
        frozen = freeze.update(game.phone, freeze_down(int(settings[SteadyButton]), s.controls), settings[SteadyStyle] != 0);
        const auto [aiming, now_active, speed] = purpose(settings, safe, trigger_aim, ratchet(int(settings[Ratchet]), s.controls) || frozen || held_back(s.controls), game.phone, game.vehicle, game.first_person);
        if (now_active && !active) ++activations;
        active = now_active;
        waiting = lock_break.update(active && aiming, game.locked_on, free_aim, motion.yaw_rate(), motion.pitch_rate(), dt, settings[LockTurn])
            && int(settings[LockOn]) == 0 && break_works;
        native_look::set_mark_look(!game.locked_on);
        native_look::set_enabled(active);
        last_turn = {};
        if (!active) return;
        if (waiting) { native_look::submit(0, 0, measured); return; } // the hand moved, the camera must not
        const double k = speed * (aiming ? settings[Ads] : 1) * (aiming && game.magnification >= 2 ? settings[Scope] : 1)
            * (game.firing ? settings[Firing] : 1);
        last_turn = {turn.yaw * k, turn.pitch * k};
        if (free_aim) {
            last_turn.yaw *= settings[AfterLockSpeed];
            last_turn.pitch *= settings[AfterLockSpeed] * settings[AfterLockVertical];
            after.hand += motion.pitch_rate() * dt;
            after.sent += last_turn.pitch * 57.29578 * (int(settings[ZoomScaling]) == 2 ? speed_left : 1);
        }
        sent_yaw += std::abs(last_turn.yaw);
        sent_pitch += std::abs(last_turn.pitch);
        native_look::submit(last_turn.yaw, last_turn.pitch, measured);
    }
    // Game thread. Free aim lasts until aiming ends; the next LT locks on as usual.
    void drive_lock(bool aiming) {
        if (free_aim) {
            if (!aiming || !game.safe || int(settings[LockOn]) != 0) {
                gameplay.set_targeting_mode(saved_mode);
                free_aim = false;
                lock_break.reset();
            }
        } else if (waiting && lock_break.wants_free_aim()) {
            saved_mode = native_look::targeting_mode(true);
            if (saved_mode != -2 && gameplay.set_targeting_mode(2) && native_look::targeting_mode(true) == 2) {
                free_aim = true;
                ++breaks;
            } else {
                break_works = false;
                log(VISE_LOG_WARN, "The game refused free aim; gyro now blends with the lock");
            }
        }
    }
    void follow_after_lock(uint64_t now, const GameState& state) {
        if (free_aim) {
            const float pitch = gameplay.camera_pitch();
            if (!after.on) { const int lines = after.lines; after = {}; after.lines = lines; after.on = true; after.from = pitch; after.at = now; }
            after.to = pitch;
            after.zoom = std::max(after.zoom, state.magnification);
        } else if (after.on) {
            after.on = false;
            if (after.lines++ < 200) log(VISE_LOG_INFO, format("after lock %.1fs up/down: controller %.1f deg, sent %.1f deg, camera pitch %+.3f (game units), zoom up to %.2f, slow=%d speed=%.2f vertical=%.2f",
                (now - after.at) * 1e-9, after.hand, after.sent, after.to - after.from, after.zoom, int(settings[AfterLockZoom]), settings[AfterLockSpeed], settings[AfterLockVertical]));
        }
    }
    void update() {
        const auto hs = hardware.status();
        const auto c = hardware.controls(now_ns());
        const auto state = gameplay.read(c.left_trigger > 0.02f);
        const auto now = now_ns();
        bool save = false;
        {
            std::lock_guard lock(mutex);
            if (state.locked_on && !game.locked_on) ++locks;
            if (state.phone != was_phone) { was_phone = state.phone; log(VISE_LOG_INFO, state.phone ? "phone camera opened" : "phone camera closed"); }
            if (state.focus != game.focus || state.driving != game.driving)
                if (wheel_lines++ < 200) log(VISE_LOG_INFO, format("at the wheel=%d focus=%d aiming=%d", state.driving, state.focus, state.aiming));
            game = state;
            game_at = now;
            drive_lock(is_aiming(c.left_trigger));
            const int zoom = int(settings[ZoomScaling]);
            native_look::set_zoom_limit(zoom == 2 ? (speed_left = zoom_speed(state.magnification, free_aim && settings[AfterLockZoom] == 0)) : 10.f);
            follow_after_lock(now, state);
            if (hs.generation != generation) { generation = hs.generation; motion.reset(); native_look::clear(); }
            if (!hs.has_gyro) { active = false; native_look::set_enabled(false); }
            // One line for each aim, so a play log shows every step from LT to the camera.
            if (active != was_active) {
                was_active = active;
                const auto updates = native_look::applied_count(), withheld = native_look::rejected_count();
                if (active) { phone_aim = state.phone; aim_at = now; aim_updates = updates; aim_withheld = withheld; sent_yaw = sent_pitch = 0; }
                else if (aim_lines++ < 400) log(VISE_LOG_INFO, format("aim %.1fs: gyro sent yaw %.1f pitch %.1f deg, camera_updates=%llu withheld=%llu last='%s' breaks=%llu zoom=%.2f fp=%d vehicle=%d phone=%d frames=%llu avg=%.1fms longest=%.0fms game_clock=%llu",
                    (now - aim_at) * 1e-9, sent_yaw * 57.29578, sent_pitch * 57.29578, (unsigned long long)(updates - aim_updates), (unsigned long long)(withheld - aim_withheld),
                    native_look::last_rejection(), (unsigned long long)breaks, state.magnification, state.first_person, state.vehicle, phone_aim,
                    (unsigned long long)frames.frames, frames.frames ? frames.sum_ms / frames.frames : 0, frames.longest_ms, (unsigned long long)frames.game_clock));
            }
            if (active) frames = native_look::frame_stats();
            if (setup.running() && !ui.open()) { setup.cancel(); motion.cancel_calibration(); }
            std::string headline = !hs.has_gyro ? hs.message : setup.running() ? "Quick Setup" : motion.calibrating() ? "Calibrating: keep the controller still"
                : active ? (waiting ? "LOCKED ON: turn the controller to break free" : free_aim ? "AIMING (broke free from the lock)" : state.phone ? "PHONE CAMERA" : state.locked_on ? "AIMING (locked on)" : "AIMING") : !state.safe ? state.suspension : state.phone && frozen ? "PHONE CAMERA: frozen"
                : int(settings[Mode]) == 0 ? "Gyro is off" : held_back(c) ? ((state.driving ? int(settings[Driving]) == 0 : int(settings[OnFoot]) == 3) ? "Gyro waits for focus mode" : "Gyro is held back") : int(settings[Mode]) == 1 ? "Ready: hold LT" : "Ready";
            Readout shown{headline, hs.has_gyro, active && !waiting, float(motion.yaw_rate()), float(motion.pitch_rate()), c.left_trigger, {}};
            if (ui.open()) {
                if (setup.running()) { shown.prompt = setup.prompt(); shown.progress = setup.progress(); }
                if (!hs.name.empty()) shown.details.push_back(hs.name);
                shown.details.push_back(format("Camera %.0f fps     Zoom %.1fx     %s%s", frames.sum_ms > 0 ? 1000 * frames.frames / frames.sum_ms : 0., state.magnification,
                    state.first_person ? "First person" : "Third person", state.vehicle ? ", vehicle" : ""));
                if (native_look::rejected_count()) shown.details.push_back(format("Last held back by: %s", native_look::last_rejection()));
            }
            ui.tick(c, settings, std::move(shown), [&](Action a) {
                if (a == Action::calibrate) motion.calibrate();
                else if (a == Action::setup) { if (hs.has_gyro) { setup.begin(); motion.calibrate(); } }
                else if (a == Action::setup_next) setup.accept();
                else if (a == Action::setup_cancel) { setup.cancel(); motion.cancel_calibration(); }
                else dirty = true;
                if (a == Action::closed) save = true;
            });
            native_look::set_zoom_scaling(settings[ZoomScaling] != 0);
            native_look::set_delay(settings[Smoothness] == 0 ? 0 : settings[Smoothness] == 1 ? 16 : 26);
            hardware.allow_mode_switch(settings[G7Raw] != 0 && settings[Mode] != 0);
            if (save && dirty) { dirty = false; settings.bias = motion.bias(); }
            else save = false;
        }
        // The game's own menu needs every button: F3 closes for it, and nothing stays held back.
        const bool paused = native_look::pause_menu_open();
        if (paused && !ui.paused_page()) ui.force_close();
        const bool owned = ui.owns_buttons() && (!paused || ui.paused_page());
        if (owned != was_owned) { was_owned = owned; if (control_lines++ < 100) log(VISE_LOG_INFO, owned ? "menu has the buttons" : "buttons are back with the game"); }
        if (now - keys_at > 250'000'000) {
            keys_at = now;
            DWORD front = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &front);
            if (front == GetCurrentProcessId())
                if (const int n = release_stuck_pad_keys(); n && control_lines++ < 100) log(VISE_LOG_INFO, format("let go of %d controller key(s) Windows still held", n));
        }
        if (owned) {
            if (!blocked_known) {
                blocked_known = true;
                blocked = menu_actions(native_look::image());
                log(VISE_LOG_INFO, format("menu open: %zu game actions held back", blocked.size()));
            }
            gameplay.block(blocked);
        }
        if (save && !settings.save(config)) log(VISE_LOG_ERROR, "Could not save gyro-aim.ini");
        if (hs.message != last_message) { last_message = hs.message; log(VISE_LOG_INFO, format("controller %04x:%04x: %s", hs.vendor, hs.product, hs.message.c_str())); }
        if (now - last_report > 10'000'000'000ull) {
            last_report = now;
            std::lock_guard lock(mutex);
            log(VISE_LOG_INFO, format("reports=%llu switches=%llu LT=%.2f native_aim=%d locked=%d fp=%d vehicle=%d driving=%d focus=%d state='%s' activations=%llu camera_calls=%llu camera_updates=%llu withheld=%llu last='%s' zoom=%.2f game_scale=%.3f targeting=%d/%d target=%d locks=%llu breaks=%llu drift=%.2f,%.2f,%.2f%s",
                (unsigned long long)hs.samples, (unsigned long long)hs.mode_switches, c.left_trigger, state.aiming, state.locked_on, state.first_person, state.vehicle, state.driving, state.focus,
                state.suspension, (unsigned long long)activations, (unsigned long long)native_look::camera_calls(), (unsigned long long)native_look::applied_count(),
                (unsigned long long)native_look::rejected_count(), native_look::last_rejection(), state.magnification, native_look::last_zoom_scale(), native_look::targeting_mode(true), native_look::targeting_mode(false), state.raw_target, (unsigned long long)locks, (unsigned long long)breaks, motion.bias()[0], motion.bias()[1], motion.bias()[2], motion.learned() ? " learned" : ""));
        }
    }
};
std::unique_ptr<Session> session;
void VISE_CALL tick(void* p, double) {
    try { static_cast<Session*>(p)->update(); } catch (...) { native_look::set_enabled(false); }
}
}
VISE_PLUGIN_ENTRY(const vise_host_api_v1* h, vise_plugin_info_v1* info) {
    if (!vise_host_compatible(h)) return VISE_ERR_ABI_MISMATCH;
    if (!info || !h->log || !h->register_tick || !h->unregister_tick || !h->target_image || !h->invoke_native) return VISE_ERR_INVALID_ARG;
    if (session) return VISE_ERR_ALREADY_REGISTERED;
    try {
        auto s = std::make_unique<Session>(h);
        vise_target_image_info_v1 image{};
        image.size = sizeof(image);
        if (h->target_image(h->ctx, &image) != VISE_OK) return VISE_ERR_UNAVAILABLE;
        std::string reason;
        const bool hooked = native_look::install(uintptr_t(image.base_address), image.image_size, image.coff_timestamp, reason);
        s->log(hooked ? VISE_LOG_INFO : VISE_LOG_ERROR, reason);
        if (!hooked) return VISE_ERR_NOT_SUPPORTED;
        s->ui.in_pause_menu = native_look::game_stopped;
        s->log(VISE_LOG_INFO, "GyroVI 0.4.2 modified by mathpmelo, version " MODS_VERSION ", " + s->ui.start(h));
        if (!s->hardware.start([p = s.get()](const Sample& m) { p->sample(m); })) return VISE_ERR_UNAVAILABLE;
        if (const auto rc = h->register_tick(h->ctx, tick, s.get(), &s->tick); rc != VISE_OK) return rc;
        vise::fill_info(info, "gyro-aim", MODS_VERSION, "caitlynfyre, modified by mathpmelo");
        session = std::move(s);
        return VISE_OK;
    } catch (...) {
        native_look::shutdown();
        return VISE_ERR_INTERNAL;
    }
}
VISE_PLUGIN_SHUTDOWN(const vise_host_api_v1* h) {
    if (session && h == session->host) session.reset();
}
