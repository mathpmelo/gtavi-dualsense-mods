#include "ui.hpp"
#include "pad.hpp"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
namespace gyro {
namespace {
vise_str_view_t view(const char* s) { return {s, std::strlen(s)}; }
enum { Up = 1, Down = 2, Left = 4, Right = 8, Accept = 16, Back = 32, Calibrate = 64, Defaults = 128, Toggle = 256, Previous = 512, Next = 1024 };
constexpr int calibrate_row = SettingCount, defaults_row = SettingCount + 1, setup_row = SettingCount + 2, pad_base = SettingCount + 10;
bool pad_row(int row) { return row >= pad_base && row < pad_base + gyro::pad::Count; }
struct Tab { const char* name; std::vector<int> rows; };
const std::vector<Tab>& tabs() {
    static const std::vector<Tab> all{
        {"SPEED", {Mode, Overall, Horizontal, Vertical, Ads, Scope, ZoomScaling, Firing, Fpp, Tpp, Vehicle, OnFoot, Driving}},
        {"MOTION", {Sideways, RollStrength, TurnStrength, InvertX, InvertRoll, InvertY, Ratchet}},
        {"SMOOTH", {Smoothness, Tremor, MotionThreshold, Smoothing, Acceleration, AccelThreshold}},
        {"LOCK-ON", {LockOn, LockTurn, AfterLockZoom, AfterLockSpeed, AfterLockVertical, TriggerThreshold}},
        {"PHONE", {Phone, SteadyButton, SteadyStyle}},
        {"PAD", [] { std::vector<int> r; for (int i = 0; i < gyro::pad::Count; i++) r.push_back(pad_base + i); return r; }()},
        {"SETUP", {setup_row, calibrate_row, G7Raw, defaults_row}},
    };
    return all;
}
// The first part of VISE's drawing table for native plugins (vise_core_get_ui_bridge). It has
// what the public drawing API lacks: fonts of our own.
struct Bridge {
    uint32_t size; void* ctx;
    void* unused[11];
    void (VISE_CALL* draw_rect)(void*, float, float, float, float, float, float, float, float, float);
    void* draw_text;
    void (VISE_CALL* draw_line)(void*, float, float, float, float, float, float, float, float, float);
    void* draw_image;
    uint32_t (VISE_CALL* load_font)(void*, const char*, float);
    void* push_font; void* pop_font;
    void (VISE_CALL* measure_text)(void*, const char*, uint32_t, float*, float*);
    void (VISE_CALL* draw_text_ex)(void*, float, float, const char*, float, float, float, float, uint32_t);
};
const Bridge* bridge() {
    static Bridge b{};
    static const bool ok = [] {
        const auto core = GetModuleHandleW(L"vise_core.dll");
        const auto get = core ? reinterpret_cast<int (VISE_CALL*)(void*, uint32_t)>(GetProcAddress(core, "vise_core_get_ui_bridge")) : nullptr;
        if (!get || !get(&b, sizeof(b)) || b.size < sizeof(b) || !b.load_font || !b.draw_text_ex || !b.measure_text || !b.draw_rect || !b.draw_line) return false;
        // VISE loads fonts from its scripts folder only: put Windows' own menu font there.
        wchar_t path[2048]{}, windows[512]{};
        GetModuleFileNameW(core, path, 2048);
        GetWindowsDirectoryW(windows, 512);
        std::error_code e;
        const auto folder = std::filesystem::path(path).parent_path() / L"scripts" / L"gyro-aim";
        std::filesystem::create_directories(folder, e);
        for (auto name : {L"segoeui.ttf", L"segoeuib.ttf"})
            std::filesystem::copy_file(std::filesystem::path(windows) / L"Fonts" / name, folder / name, std::filesystem::copy_options::skip_existing, e);
        return std::filesystem::exists(folder / L"segoeuib.ttf", e);
    }();
    return ok ? &b : nullptr;
}
struct Colour { float r, g, b, a; };
constexpr Colour white{1, 1, 1, 1}, light{.93f, .95f, .97f, 1}, grey{.62f, .67f, .74f, 1}, dark{.04f, .05f, .08f, 1}, red{1, .30f, .35f, 1}, green{.25f, .88f, .52f, 1};
}
int32_t VISE_CALL Ui::select(void* p, vise_handle_t) {
    auto& s = *static_cast<Ui*>(p);
    // VISE goes on calling our row "selected" after the pause menu is gone, and other menus of the
    // game (food in a cupboard or fridge) send their A the same way. That A is the game's.
    if (s.in_pause_menu && !s.in_pause_menu()) {
        if (s.refused_logged++ < 20) s.note("A pressed in another game menu: left to the game");
        return 0;
    }
    if (!s.host || s.host->set_pause_page_active(s.host->ctx, s.pause, 1) != VISE_OK) return 0;
    s.awaiting_release = true; // the A press that opened the page is not a menu press
    s.live = false;
    s.page = true;
    s.note("opened from the pause menu");
    return 1;
}
int32_t VISE_CALL Ui::command(void* p, vise_handle_t, const vise_pause_command_v1* c) {
    auto& s = *static_cast<Ui*>(p);
    if (!s.page) return 0;
    // Moving, changing page and going back all arrive here as "unknown". Keep them from the menu
    // behind the page; what was pressed is read from the controller and the keyboard in tick.
    if (c && s.commands_logged < 12) { ++s.commands_logged; char t[64]; std::snprintf(t, sizeof(t), "pause page command kind=%u event=%llX", c->kind, (unsigned long long)c->event_rva); s.note(t); }
    return 1;
}
void Ui::note(const std::string& text) {
    const std::string line = "[gyro-aim] " + text;
    if (host && host->log) host->log(host->ctx, VISE_LOG_INFO, view(line.c_str()));
}
void VISE_CALL Ui::keyboard(void* p, uint32_t vk, int32_t down, uint32_t modifiers) {
    if (modifiers & VISE_KEY_MOD_REPEAT) return;
    const unsigned bit = vk == VK_UP ? Up : vk == VK_DOWN ? Down : vk == VK_LEFT ? Left : vk == VK_RIGHT ? Right
        : vk == VK_RETURN ? Accept : vk == VK_BACK || vk == VK_ESCAPE ? Back : vk == VK_F3 ? Toggle
        : vk == VK_PRIOR || vk == 'Q' ? Previous : vk == VK_NEXT || vk == 'E' ? Next : 0;
    auto& s = *static_cast<Ui*>(p);
    if (down) { s.keys.fetch_or(bit); if (bit == Toggle || s.open()) s.pressed.fetch_or(bit); }
    else s.keys.fetch_and(~bit);
}
std::string Ui::start(const vise_host_api_v1* h) {
    stop();
    host = h;
    if (!h->register_hud || !h->unregister_hud || h->register_hud(h->ctx, draw, this, &hud) != VISE_OK) { hud = {}; return "menu unavailable: VISE overlay drawing is off"; }
    if (h->register_key && h->unregister_key && h->register_key(h->ctx, keyboard, this, &key) != VISE_OK) key = {};
    if (h->register_pause_entry && h->unregister_pause_entry && h->set_pause_page_active && h->return_to_pause_entry) {
        vise_pause_entry_desc_v1 d{sizeof(d), 0, view("Gyro Aim"), select, command, this};
        if (h->register_pause_entry(h->ctx, &d, &pause) != VISE_OK) pause = {};
    }
    return std::string("menu: F3 ") + (key.id ? "ready" : "unavailable") + ", pause menu entry " + (pause.id ? "ready" : "unavailable") + ", font " + (bridge() ? "Segoe UI" : "VISE's own");
}
void Ui::stop() {
    if (!host) return;
    page = live = false;
    if (pause.id) { host->set_pause_page_active(host->ctx, pause, 0); host->unregister_pause_entry(host->ctx, pause); }
    if (key.id) host->unregister_key(host->ctx, key);
    if (hud.id) host->unregister_hud(host->ctx, hud);
    pause = {}; key = {}; hud = {};
    host = nullptr;
}
void Ui::close() {
    if (page.exchange(false) && pause.id) host->return_to_pause_entry(host->ctx, pause);
    live = false;
}
bool Ui::owns_buttons() const { return open() || closing; }
// The press that closes the menu must not also act in the game. Only the buttons down at that
// moment count, and for a second at most: whatever happens after that belongs to the game.
void Ui::hand_back(unsigned current, uint64_t now) {
    keys = 0; // a key whose release never arrived must not count as held
    closing = current & ~Toggle;
    closing_until = now + 1000;
}
void Ui::force_close() {
    std::lock_guard lock(mutex);
    if (!page) live = false;
    closing = 0;
}
void Ui::tick(const Controls& c, Settings& cfg, Readout now_shown, const std::function<void(Action)>& action) {
    std::lock_guard lock(mutex);
    display = cfg;
    readout = std::move(now_shown);
    if (!host) return;
    const uint64_t now = GetTickCount64();
    const unsigned pad = (c.up ? Up : 0) | (c.down ? Down : 0) | (c.left ? Left : 0) | (c.right ? Right : 0)
        | (c.accept ? Accept : 0) | (c.back ? Back : 0) | (c.calibrate ? Calibrate : 0) | (c.defaults ? Defaults : 0)
        | (c.lb ? Previous : 0) | (c.rb ? Next : 0);
    unsigned current = keys.load() | pad;
    const unsigned taps = pressed.exchange(0); // also catches a key pressed and released between ticks
    unsigned edge = (current & ~previous) | taps;
    previous = current;
    constexpr unsigned repeats = Up | Down | Left | Right;
    if (edge) { repeat_at = now + 350; held_since = now; }
    else if ((current & repeats) && now >= repeat_at) { edge = current & repeats; repeat_at = now + (now - held_since > 1500 ? 30 : 60); }
    if (closing) closing = now < closing_until && !open() ? closing & current : 0;
    if (page && in_pause_menu && !in_pause_menu()) { // the game goes on: the page has no menu under it
        page = false; awaiting_release = leaving = false;
        host->set_pause_page_active(host->ctx, pause, 0);
        note("page closed: the game goes on");
        action(Action::closed);
        return;
    }
    if (leaving) { // the page stays until B is up, so that the pause menu never sees that B
        if ((current & Back) && now < leaving_until) return;
        leaving = false;
        close(); hand_back(current, now); action(Action::closed);
        return;
    }
    if (awaiting_release) { if (!current) awaiting_release = false; return; }
    if ((edge & Toggle) && !page) { live = !live; if (!live) { hand_back(current, now); action(Action::closed); } return; }
    if (!open()) return;
    if (now >= pad_read_at) { pad_read_at = now + 1000; gyro::pad::refresh(); }
    if (!readout.prompt.empty()) { // one thing at a time
        if (edge & Accept) action(Action::setup_next);
        else if (edge & Back) action(Action::setup_cancel);
        return;
    }
    if ((edge & Back) && page) { leaving = true; leaving_until = now + 500; return; }
    if (edge & Back) { close(); hand_back(current, now); action(Action::closed); return; }
    const auto& rows = tabs()[tab].rows;
    const int n = int(rows.size()), row = rows[selected];
    if (edge & (Previous | Next)) { tab = (tab + (edge & Next ? 1 : int(tabs().size()) - 1)) % int(tabs().size()); selected = 0; }
    else if (edge & Up) selected = (selected + n - 1) % n;
    else if (edge & Down) selected = (selected + 1) % n;
    else if ((edge & (Left | Right | Accept)) && row < SettingCount) {
        auto& sp = specs[row];
        float v = cfg.value[row];
        if (sp.choices) {
            v += (edge & Left) ? -1.f : 1.f;
            if (v > sp.high) v = sp.low;
            if (v < sp.low) v = sp.high;
        } else if (edge & Accept) v = sp.initial; // A puts one value back
        else v = std::round((v + ((edge & Left) ? -sp.step : sp.step)) / sp.step) * sp.step;
        cfg.set(row, v);
        action(Action::changed);
    } else if ((edge & (Left | Right | Accept)) && pad_row(row)) {
        gyro::pad::change(row - pad_base, (edge & Left) ? -1 : (edge & Right) ? 1 : 0);
    } else if ((edge & Calibrate) || ((edge & Accept) && row == calibrate_row)) action(Action::calibrate);
    else if ((edge & Accept) && row == setup_row) action(Action::setup);
    else if ((edge & Accept) && row == defaults_row) {
        const auto drift = cfg.bias;
        const auto drift_for = cfg.bias_for;
        cfg = Settings{};
        cfg.bias = drift;
        cfg.bias_for = drift_for;
        action(Action::defaults);
    }
    display = cfg;
}
void VISE_CALL Ui::draw(void* p, const vise_draw_api_v1* d) {
    auto& s = *static_cast<Ui*>(p);
    if (!s.open() || !d || !d->draw_rect || !d->draw_text) return;
    std::lock_guard lock(s.mutex);
    // VISE's own menu proportions, on a 1080-line screen.
    const float k = std::clamp(d->viewport_height / 1080.f, 0.65f, 2.2f);
    auto px = [](float v) { return std::floor(v + .5f); };
    auto u = [&](float v) { return px(v * k); };
    const Bridge* b = bridge();
    if (b && s.fonts.size != k && s.fonts.loads < 4) { // a few window sizes; VISE keeps every font it loads
        s.fonts = {k, b->load_font(b->ctx, "gyro-aim/segoeuib.ttf", 48 * k), b->load_font(b->ctx, "gyro-aim/segoeui.ttf", 23 * k),
                   b->load_font(b->ctx, "gyro-aim/segoeuib.ttf", 23 * k), b->load_font(b->ctx, "gyro-aim/segoeui.ttf", 18 * k), s.fonts.loads + 1};
    }
    const bool fonts = b && s.fonts.title && s.fonts.body && s.fonts.bold && s.fonts.small;
    enum Face { Title, Body, Bold, Small };
    auto id = [&](Face f) { return f == Title ? s.fonts.title : f == Body ? s.fonts.body : f == Bold ? s.fonts.bold : s.fonts.small; };
    auto scale = [&](Face f) { return k * (f == Title ? 2.6f : f == Small ? 1.f : 1.2f); };
    auto measure = [&](Face f, const std::string& t, float& w, float& h) {
        w = h = 0;
        if (fonts) b->measure_text(b->ctx, t.c_str(), id(f), &w, &h);
        else if (d->measure_text) d->measure_text(d->ctx, {t.c_str(), t.size()}, scale(f), &w, &h);
        if (h <= 0) { h = 13 * scale(f); w = float(t.size()) * 7 * scale(f); }
    };
    auto rect = [&](float x, float y, float w, float h, Colour c) {
        if (b) b->draw_rect(b->ctx, x, y, w, h, c.r, c.g, c.b, c.a, 0);
        else d->draw_rect(d->ctx, x, y, w, h, c.r, c.g, c.b, c.a, 0);
    };
    auto line = [&](float x1, float y1, float x2, float y2, Colour c, float t) {
        if (b) b->draw_line(b->ctx, x1, y1, x2, y2, c.r, c.g, c.b, c.a, t);
        else if (d->draw_line) d->draw_line(d->ctx, x1, y1, x2, y2, c.r, c.g, c.b, c.a, t);
    };
    // at: 0 left, .5 centre, 1 right of x; always centred on y. Returns the width.
    auto text = [&](Face f, float x, float y, const std::string& t, Colour c, float at = 0) {
        float w, h;
        measure(f, t, w, h);
        x = px(x - w * at); y = px(y - h * .5f);
        if (fonts) b->draw_text_ex(b->ctx, x, y, t.c_str(), c.r, c.g, c.b, c.a, id(f));
        else d->draw_text(d->ctx, x, y, {t.c_str(), t.size()}, scale(f), c.r, c.g, c.b, c.a, VISE_TEXT_ALIGN_LEFT);
        return w;
    };
    auto blend = [](Colour a, Colour c, float t) { return Colour{a.r + (c.r - a.r) * t, a.g + (c.g - a.g) * t, a.b + (c.b - a.b) * t, a.a + (c.a - a.a) * t}; };
    auto gradient = [&](float x, float y, float w, float h, Colour from, Colour to) {
        constexpr int bands = 26;
        for (int i = 0; i < bands; i++) { const float y0 = px(y + h * i / bands), y1 = px(y + h * (i + 1) / bands); rect(x, y0, w, y1 - y0, blend(from, to, float(i) / (bands - 1))); }
    };
    auto chevron = [&](float x, float y, float side, Colour c) { const float r = 4.5f * k; line(x - side * r * .5f, y - r, x + side * r * .5f, y, c, 2 * k); line(x + side * r * .5f, y, x - side * r * .5f, y + r, c, 2 * k); };

    const auto& tab = tabs()[s.tab];
    size_t most = 0;
    for (auto& t : tabs()) most = std::max(most, t.rows.size());
    const float w = u(560), head = u(102), bar = u(38), row_h = u(38), foot = u(32), pad = u(14), gap = u(6);
    const float list_h = row_h * float(most);
    const float x = s.page ? px((d->viewport_width - w) * .5f) : px(d->viewport_width * .024f);
    float y = px(d->viewport_height * .036f);
    const float top = y;

    gradient(x, y, w, head, {.75f, .10f, .15f, .99f}, {.36f, .03f, .06f, .99f});
    rect(x, y + head - u(2), w, u(2), red);
    text(Title, x + w * .5f + u(2), y + head * .5f + u(1), "GYRO AIM", {0, 0, 0, .6f}, .5f);
    text(Title, x + w * .5f, y + head * .5f - u(1), "GYRO AIM", white, .5f);
    y += head;

    rect(x, y, w, bar, {0, 0, 0, .97f});
    const float cell = w / float(tabs().size());
    for (size_t i = 0; i < tabs().size(); i++) {
        const bool on = int(i) == s.tab;
        if (on) rect(px(x + cell * i), y + bar - u(3), px(cell), u(3), red);
        text(on ? Bold : Small, x + cell * (float(i) + .5f), y + bar * .5f - u(1), tabs()[i].name, on ? white : Colour{.75f, .79f, .85f, 1}, .5f);
    }
    y += bar;

    rect(x, y, w, list_h, {.045f, .055f, .08f, .95f});
    for (size_t i = 0; i < tab.rows.size(); i++) {
        const int row = tab.rows[i];
        const bool on = int(i) == s.selected;
        const float ry = y + row_h * float(i), cy = ry + row_h * .5f;
        if (on) { rect(x, ry, w, row_h, {.95f, .96f, .98f, .99f}); rect(x, ry, u(4), row_h, {.80f, .10f, .16f, 1}); }
        else if (i & 1) rect(x, ry, w, row_h, {1, 1, 1, .025f});
        const Colour ink = on ? dark : light;
        text(on ? Bold : Body, x + pad, cy, pad_row(row) ? gyro::pad::spec(row - pad_base).label : row < SettingCount ? specs[row].label : row == setup_row ? "Quick Setup" : row == calibrate_row ? "Calibrate Gyro" : "Reset All Settings", ink);
        if (pad_row(row)) {
            namespace P = gyro::pad;
            const int pr = row - pad_base;
            const auto& sp = P::spec(pr);
            const float edge = x + w - pad;
            if (!P::installed(pr)) { text(Small, edge, cy, "Not Installed", on ? Colour{.35f, .38f, .44f, 1} : grey, 1); continue; }
            if (P::button(pr)) { text(Small, edge - u(16), cy, "A  Play", on ? dark : grey, 1); chevron(edge - u(3), cy, 1, ink); continue; }
            if (sp.choices && sp.high == 1) {
                const bool yes = P::value(pr) != 0;
                const float tw = u(54), th = u(25);
                rect(edge - tw, px(cy - th * .5f), tw, th, yes ? Colour{.75f, .10f, .15f, 1} : on ? Colour{.72f, .75f, .80f, 1} : Colour{.20f, .23f, .28f, 1});
                text(Small, edge - tw * .5f, cy, yes ? "ON" : "OFF", yes || !on ? white : dark, .5f);
                continue;
            }
            if (on) chevron(edge - u(3), cy, 1, dark);
            const float tw = text(on ? Bold : Body, edge - u(16), cy, P::text(pr), ink, 1);
            if (on) chevron(edge - u(16) - tw - u(12), cy, -1, dark);
            continue;
        }
        if (row >= SettingCount) { chevron(x + w - pad - u(3), cy, 1, ink); continue; }
        const bool toggle = specs[row].choices && specs[row].high == 1;
        const std::string value = s.display.text(row);
        if (toggle) {
            const bool yes = s.display.value[row] != 0;
            const float tw = u(54), th = u(25);
            rect(x + w - pad - tw, px(cy - th * .5f), tw, th, yes ? Colour{.75f, .10f, .15f, 1} : on ? Colour{.72f, .75f, .80f, 1} : Colour{.20f, .23f, .28f, 1});
            text(Small, x + w - pad - tw * .5f, cy, yes ? "ON" : "OFF", yes || !on ? white : dark, .5f);
            continue;
        }
        const float edge = x + w - pad;
        if (on) chevron(edge - u(3), cy, 1, dark);
        const float tw = text(on ? Bold : Body, edge - u(16), cy, value, ink, 1);
        if (on) chevron(edge - u(16) - tw - u(12), cy, -1, dark);
    }
    y += list_h;

    rect(x, y, w, foot, {0, 0, 0, .97f});
    text(Small, x + pad, y + foot * .5f, !s.readout.prompt.empty() ? "B  Cancel Setup" : s.page ? "B  Back" : "B / F3  Close", grey);
    text(Small, x + w * .5f, y + foot * .5f, "LB / RB  Pages", grey, .5f);
    text(Small, x + w - pad, y + foot * .5f, std::to_string(s.selected + 1) + " / " + std::to_string(tab.rows.size()), grey, 1);
    y += foot + gap;

    // Explanation of the selected row, broken into lines that fit.
    const int row = tab.rows[s.selected];
    const bool asking = !s.readout.prompt.empty();
    std::string help = asking ? s.readout.prompt : pad_row(row) ? std::string(gyro::pad::spec(row - pad_base).help) : row == setup_row ? "New controller? Press A and follow three short steps. It learns which way is up and right for you."
        : row < SettingCount ? specs[row].help : row == calibrate_row ? "Put the controller on a table, press A and wait one second. Removes slow drift."
        : "Puts every setting back to how it came. Keeps the calibration.";
    std::vector<std::string> wrapped{""};
    for (size_t i = 0; i < help.size();) {
        const size_t e = std::min(help.find(' ', i), help.size());
        const std::string word = help.substr(i, e - i), longer = wrapped.back().empty() ? word : wrapped.back() + " " + word;
        float tw, th;
        measure(Body, longer, tw, th);
        if (tw > w - 2 * pad && !wrapped.back().empty()) wrapped.push_back(word); else wrapped.back() = longer;
        i = e + 1;
    }
    const bool pad_number = !asking && pad_row(row) && !gyro::pad::button(row - pad_base) && !gyro::pad::spec(row - pad_base).choices && gyro::pad::installed(row - pad_base);
    const bool number = !asking && ((row < SettingCount && !specs[row].choices) || pad_number);
    const float step = u(27), help_h = step * float(wrapped.size()) + u(number ? 48 : asking ? 42 : 22);
    rect(x, y, w, help_h, {.045f, .055f, .08f, .95f});
    rect(x, y, w, u(2), red);
    for (size_t i = 0; i < wrapped.size(); i++) text(Body, x + pad, y + u(12) + step * (float(i) + .5f), wrapped[i], light);
    if (number) text(Small, x + pad, y + help_h - u(17), "Hold left / right to change fast.  A: back to " + (pad_number ? gyro::pad::initial_text(row - pad_base) : [&] { Settings f; return f.text(row); }()), grey);
    if (asking) {
        rect(x + pad, y + help_h - u(18), w - 2 * pad, u(6), {1, 1, 1, .12f});
        rect(x + pad, y + help_h - u(18), (w - 2 * pad) * std::clamp(s.readout.progress, 0.f, 1.f), u(6), green);
    }
    y += help_h + gap;

    // What the gyro is doing now.
    const float details = u(20) * float(s.readout.details.size());
    const float now_h = u(44) + u(34) + details + u(8);
    rect(x, y, w, now_h, {.045f, .055f, .08f, .95f});
    rect(x, y, u(4), now_h, s.readout.good ? green : red);
    text(Bold, x + pad, y + u(22), s.readout.headline, s.readout.aiming ? green : white);
    // Meters: the marker follows the hand, full width is 120 degrees a second.
    auto meter = [&](float mx, float mw, const char* name, float v, bool centred) {
        const float my = y + u(58), ty = my + u(1);
        const float tw = text(Small, mx, my, name, grey) + u(8);
        const float bx = px(mx + tw), bw = px(mw - tw), h = u(6);
        rect(bx, px(ty - h * .5f), bw, h, {1, 1, 1, .12f});
        v = std::clamp(v, centred ? -1.f : 0.f, 1.f);
        const float mid = centred ? bx + bw * .5f : bx, to = mid + v * (centred ? bw * .5f : bw);
        rect(std::min(mid, to), px(ty - h * .5f), std::max(u(2), std::abs(to - mid)), h, red);
    };
    const float third = (w - 2 * pad - 2 * u(16)) / 3;
    meter(x + pad, third, "L / R", -s.readout.sideways / 120, true);
    meter(x + pad + third + u(16), third, "U / D", s.readout.vertical / 120, true);
    meter(x + pad + 2 * (third + u(16)), third, "LT", s.readout.trigger, false);
    for (size_t i = 0; i < s.readout.details.size(); i++) text(Small, x + pad, y + u(78) + u(20) * (float(i) + .5f), s.readout.details[i], grey);
    y += now_h;
    (void)top;
}
}
