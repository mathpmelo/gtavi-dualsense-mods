// Native LookInputBlock ABI independently checked against a local
// 1.0.2.1 image. Reference: VODKA mouselook.rs, Darner callhook convention.
// Generated entry/return stubs use the same Microsoft x64 ABI convention.
#include "native_look.hpp"
#include "flow.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <MinHook.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <vector>

namespace gyro::native_look {
namespace {
constexpr uintptr_t kLookPull = 0x00e4e3d0;
constexpr uint64_t kImageSize = 0x0b06d000;
constexpr uint32_t kTimestamp = 0x6af783d4;
constexpr uint64_t kStaleNs = 250'000'000;
constexpr uint64_t kBlendNs = 1'500'000;
constexpr std::array<uint8_t, 64> kLookBytes = {
    0x41,0x57,0x41,0x56,0x56,0x57,0x55,0x53,0x48,0x83,0xec,0x58,
    0xc5,0x78,0x29,0x44,0x24,0x40,0xc5,0xf8,0x29,0x7c,0x24,0x30,
    0xc5,0xf8,0x29,0x74,0x24,0x20,0x89,0xd3,0x48,0x89,0xce,0x48,
    0x81,0xc1,0xa0,0x00,0x00,0x00,0x31,0xd2,0x31,0xed,0xe8,0x1d,
    0x8a,0x4b,0xff,0x48,0x8d,0x8e,0x40,0x01,0x00,0x00,0x31,0xd2,
    0xe8,0xaf,0x88,0x4b
};
// All globals and the HUD table ABI are from the same verified build and
// independently present in VODKA's native mouse menu suppression path.
constexpr uintptr_t kEngineTime = 0x0abbef40;
// Written by SET_PLAYER_TARGETING_MODE (0x45101A0), read by 0x954900.
constexpr uintptr_t kTargetingOverride = 0x06d31898;
constexpr uintptr_t kTargetingSetting = 0x0876688c;
constexpr uintptr_t kFrontend = 0x09848c01;
constexpr uintptr_t kUserPause = 0x0abbe2e0;
constexpr uintptr_t kMenuPause = 0x0abbe2e1;
constexpr uintptr_t kSysPause = 0x07446278;
constexpr uintptr_t kExtraPause = 0x07453ed0;
constexpr uintptr_t kModalMgr = 0x09e24df8;
constexpr uintptr_t kLocalPlayer = 0x0ab56e38;
constexpr uintptr_t kHudMgr = 0x0999abd8;
constexpr uintptr_t kHudStateVfn = 0x04df8430;
constexpr uint32_t kHudPause = 0x01c46ad2;
constexpr uint32_t kHudShop = 0x4ce02008;
constexpr uint32_t kHudWheel = 0x2c790e9c;

struct Regs {
    uint64_t r11, r10, r9, r8, rdx, rcx, rax, flags, ret;
};
static_assert(offsetof(Regs, ret) == 64);
using Before = void (*)(Regs*) noexcept;
using After = void (*)(uint64_t, uint64_t*) noexcept;
struct Call { uint64_t ret; uintptr_t block; };
thread_local struct CallStack {
    std::array<Call, 64> frames{};
    unsigned depth{};
} calls;

std::atomic<uintptr_t> image_base{};
std::atomic<bool> hook_installed{}, enabled{}, scale_zoom{true}, mark_look{true};
std::atomic<const char*> last_reject{"none"};
std::atomic<uint64_t> look_calls{}, last_look_ms{};
std::atomic<double> delay_ns{26e6};
std::atomic<float> zoom_limit{1.0f}, seen_scale{1.0f};
void reject(const char* why) noexcept { last_reject.store(why, std::memory_order_relaxed); }
std::atomic<uint64_t> applied{}, rejected{};
void* hook_entry{};
void* after_entry{};
void* trampoline{};
std::mutex pending_mutex;
using Delta = Flow::Step;
Flow flow;
FrameStats stats; // under pending_mutex
struct Latch {
    Delta delta;
    uintptr_t block{};
    uint64_t at{};
    std::array<uintptr_t, 8> blended{};
    size_t blended_count{};
} latch;

uint64_t now_ns() noexcept {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

bool read_bytes(uintptr_t at, void* dst, size_t length) noexcept {
    __try {
        std::memcpy(dst, reinterpret_cast<const void*>(at), length);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
template<class T> bool read(uintptr_t at, T& out) noexcept {
    return read_bytes(at, &out, sizeof(out));
}
bool pointer_ok(uintptr_t p) noexcept {
    return p >= 0x10000 && (p >> 47) == 0 && (p & 3) == 0;
}

// A HUD component that cannot be read counts as not shown: an unreadable widget
// must not switch the gyro off. Runs only when actual gyro movement is pending.
bool hud_visible(uintptr_t base, uintptr_t entries, uint16_t count,
                 uint32_t hash, bool& known) noexcept {
    size_t lo = 0, hi = count;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const auto entry = entries + mid * 16;
        uint32_t found{};
        if (!read(entry, found)) { known = false; return false; }
        if (found < hash) lo = mid + 1;
        else if (found > hash) hi = mid;
        else {
            uintptr_t comp{}, vtbl{}, fn{};
            uint8_t state{}; uint16_t flags{}; uint32_t visibility{};
            if (!read(entry + 8, comp) || !pointer_ok(comp) ||
                !read(comp, vtbl) || !pointer_ok(vtbl) ||
                !read(vtbl + 0x28, fn)) { known = false; return false; }
            // Unknown components are not interpreted as this build's standard
            // visibility layout, matching the runner's type check.
            if (fn != base + kHudStateVfn) return false;
            if (!read(comp + 0x3a, state) || !read(comp + 0x38, flags) ||
                !read(comp + 0x34, visibility)) { known = false; return false; }
            return state == 2 && flags == 0 &&
                   ((visibility & 2) != 0 || (visibility & 1) == 0);
        }
    }
    return false;
}

bool live_input_allowed(uintptr_t base) noexcept {
    if (!base) { reject("no image"); return false; }
    const auto window = GetForegroundWindow();
    DWORD foreground_pid{};
    GetWindowThreadProcessId(window, &foreground_pid);
    if (foreground_pid != GetCurrentProcessId()) { reject("game not in front"); return false; }
    for (auto rva : {kFrontend, kUserPause, kMenuPause, kSysPause}) {
        uint8_t flag{};
        if (!read(base + rva, flag) || flag != 0) { reject("pause menu"); return false; }
    }
    uintptr_t player{}, modal{}, hud{}, entries{};
    uint32_t extra{}; uint16_t count{};
    if (!read(base + kLocalPlayer, player) || !pointer_ok(player)) { reject("no player"); return false; }
    if (read(base + kExtraPause, extra) && extra != 0) { reject("extra pause"); return false; }
    if (read(base + kModalMgr, modal) && pointer_ok(modal)) {
        uint32_t modal_count{};
        if (read(modal + 0x14, modal_count) && modal_count != 0) { reject("message box"); return false; }
    }
    if (!read(base + kHudMgr, hud) || !pointer_ok(hud) ||
        !read(hud + 0x20, entries) || !pointer_ok(entries) ||
        !read(hud + 0x28, count) || count == 0 || count > 4096) return true;
    bool known = true;
    if (hud_visible(base, entries, count, kHudPause, known)) { reject("HUD pause"); return false; }
    if (hud_visible(base, entries, count, kHudShop, known)) { reject("shop"); return false; }
    if (hud_visible(base, entries, count, kHudWheel, known)) { reject("weapon wheel"); return false; }
    return true;
}

bool apply_block(uintptr_t block, const Delta& delta, bool zoom,
                 uint32_t engine_ms, bool mark) noexcept {
    __try {
        auto* p = reinterpret_cast<uint8_t*>(block);
        auto* h = reinterpret_cast<float*>(p);
        auto* v = reinterpret_cast<float*>(p + 4);
        float sx = 1, sy = 1;
        if (zoom) {
            sx = *reinterpret_cast<float*>(p + 0x30);
            sy = *reinterpret_cast<float*>(p + 0x34);
            // The game multiplies every look source by this, the mouse included. Zero means that
            // the game wants no look input at all; only nonsense is replaced.
            if (!std::isfinite(sx) || sx < 0 || sx > 10) sx = 1;
            if (!std::isfinite(sy) || sy < 0 || sy > 10) sy = 1;
            seen_scale.store(sx, std::memory_order_relaxed);
            const float limit = zoom_limit.load(std::memory_order_relaxed);
            sx = std::min(sx, limit);
            sy = std::min(sy, limit);
        }
        if (!std::isfinite(*h) || !std::isfinite(*v)) return false;
        const double dh = delta.yaw * sx, dp = delta.pitch * sy;
        const double next_h = *h + dh, next_p = *v + dp;
        if (!std::isfinite(next_h) || !std::isfinite(next_p) ||
            std::abs(next_h) > std::numeric_limits<float>::max() ||
            std::abs(next_p) > std::numeric_limits<float>::max()) return false;
        *h = static_cast<float>(next_h);
        *v = static_cast<float>(next_p);
        *reinterpret_cast<uint32_t*>(p + 0x90) = engine_ms; // last look input
        p[0x94] = 1;                                        // looking right now
        // +0x8C is the right stick's deflection. VODKA's mouse aim, known to work in every aim
        // camera, reports a full push. Not while a target is locked: there it means "leave it".
        if (mark) *reinterpret_cast<float*>(p + 0x8c) = 1.0f;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

Delta take_delta(uintptr_t block, uint64_t now, uint32_t engine_ms) noexcept {
    std::lock_guard lock(pending_mutex);
    if (latch.block && latch.block != block && now >= latch.at &&
        now - latch.at < kBlendNs) {
        for (size_t i = 0; i < latch.blended_count; ++i)
            if (latch.blended[i] == block) return {};
        if (latch.blended_count == latch.blended.size()) return {};
        latch.blended[latch.blended_count++] = block;
        return latch.delta;
    }
    if (stats.last && now > stats.last && now - stats.last < kStaleNs) {
        const double ms = (now - stats.last) * 1e-6;
        ++stats.frames;
        stats.sum_ms += ms;
        stats.longest_ms = std::max(stats.longest_ms, ms);
        const double game = engine_ms - stats.engine;
        if (game > 0.6 * ms && game < 1.6 * ms) ++stats.game_clock;
    }
    stats.last = now;
    stats.engine = engine_ms;
    if (flow.newest() > 0 && double(now) - flow.newest() > double(kStaleNs)) {
        if (flow.waiting()) { reject("stale motion"); rejected.fetch_add(1, std::memory_order_relaxed); }
        flow.clear();
    }
    const Delta out = flow.take(now, engine_ms, delay_ns.load(std::memory_order_relaxed));
    latch = {};
    latch.delta = out;
    latch.block = block;
    latch.at = now;
    return out;
}

void returned(uint64_t, uint64_t* return_slot) noexcept {
    // Every intercepted call owns one fixed TLS stack entry, even when the
    // user disables gyro while the original function is running.
    if (!calls.depth) std::terminate();
    const auto call = calls.frames[--calls.depth];
    *return_slot = call.ret;
    if (!enabled.load(std::memory_order_acquire)) return;
    const auto base = image_base.load(std::memory_order_relaxed);
    uint32_t ms{};
    const bool clock = read(base + kEngineTime, ms);
    const auto delta = take_delta(call.block, now_ns(), ms);
    if (delta.yaw == 0 && delta.pitch == 0) return;
    if (!clock || !live_input_allowed(base)) {
        clear();
        rejected.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (!enabled.load(std::memory_order_acquire)) return;
    if (apply_block(call.block, delta, scale_zoom.load(std::memory_order_relaxed), ms,
                    mark_look.load(std::memory_order_relaxed)))
        applied.fetch_add(1, std::memory_order_relaxed);
    else { reject("camera block"); rejected.fetch_add(1, std::memory_order_relaxed); }
}

void entered(Regs* regs) noexcept {
    look_calls.fetch_add(1, std::memory_order_relaxed);
    last_look_ms.store(GetTickCount64(), std::memory_order_relaxed);
    if (!enabled.load(std::memory_order_acquire) || !pointer_ok(regs->rcx) ||
        calls.depth == calls.frames.size()) return;
    calls.frames[calls.depth++] = {regs->ret, static_cast<uintptr_t>(regs->rcx)};
    regs->ret = reinterpret_cast<uint64_t>(after_entry);
}

void append64(std::vector<uint8_t>& out, uint64_t value) {
    for (unsigned i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}
void bytes(std::vector<uint8_t>& out, std::initializer_list<uint8_t> part) {
    out.insert(out.end(), part);
}

std::vector<uint8_t> make_before(Before before, uintptr_t resume) {
    std::vector<uint8_t> c{0x9c,0x50,0x51,0x52,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53};
    bytes(c, {0x48,0x81,0xec,0x88,0,0,0});
    for (uint8_t x = 0; x < 6; ++x)
        bytes(c, {0xf3,0x0f,0x7f,static_cast<uint8_t>(0x44 | (x << 3)),0x24,
                  static_cast<uint8_t>(0x20 + 0x10 * x)});
    bytes(c, {0x48,0x8d,0x8c,0x24,0x88,0,0,0,0x48,0xb8});
    append64(c, reinterpret_cast<uint64_t>(before));
    bytes(c, {0xff,0xd0});
    for (uint8_t x = 0; x < 6; ++x)
        bytes(c, {0xf3,0x0f,0x6f,static_cast<uint8_t>(0x44 | (x << 3)),0x24,
                  static_cast<uint8_t>(0x20 + 0x10 * x)});
    bytes(c, {0x48,0x81,0xc4,0x88,0,0,0,0x41,0x5b,0x41,0x5a,0x41,0x59,
              0x41,0x58,0x5a,0x59,0x58,0x9d,0xff,0x25,0,0,0,0});
    append64(c, resume);
    return c;
}

std::vector<uint8_t> make_after(After after) {
    std::vector<uint8_t> c{0x48,0x83,0xec,0x08,0x50,0x48,0x83,0xec,0x30,
                          0xf3,0x0f,0x7f,0x44,0x24,0x20,
                          0x48,0x89,0xc1,0x48,0x8d,0x54,0x24,0x38,0x48,0xb8};
    append64(c, reinterpret_cast<uint64_t>(after));
    bytes(c, {0xff,0xd0,0xf3,0x0f,0x6f,0x44,0x24,0x20,
              0x48,0x83,0xc4,0x30,0x58,0xc3});
    return c;
}

void* executable(const std::vector<uint8_t>& code) {
    void* page = VirtualAlloc(nullptr, code.size(), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!page) return nullptr;
    std::memcpy(page, code.data(), code.size());
    DWORD old{};
    if (!VirtualProtect(page, code.size(), PAGE_EXECUTE_READ, &old)) {
        VirtualFree(page, 0, MEM_RELEASE);
        return nullptr;
    }
    FlushInstructionCache(GetCurrentProcess(), page, code.size());
    return page;
}

// VODKA's own mouse aim hooks the same entry (E9 rel32 + three NOPs).
bool original_or_vodka_hook(uintptr_t entry, std::string& reason) {
    std::array<uint8_t, 64> found{};
    if (!read_bytes(entry, found.data(), found.size())) {
        reason = "Native look code is unreadable"; return false;
    }
    if (found == kLookBytes) return true;
    if (found[0] != 0xe9 || found[5] != 0x90 || found[6] != 0x90 || found[7] != 0x90 ||
        std::memcmp(found.data() + 8, kLookBytes.data() + 8, found.size() - 8) != 0) {
        reason = "Native look bytes differ from 1.0.2.1 and the recognized VODKA hook";
        return false;
    }
    // Only the entry is redirected and the body is intact, so chaining is safe whatever the
    // thunk looks like: MinHook relocates the jump into the trampoline.
    int32_t rel{}; std::memcpy(&rel, found.data() + 1, 4);
    uint8_t probe{};
    if (!read(entry + 5 + static_cast<intptr_t>(rel), probe)) {
        reason = "The existing look hook points nowhere"; return false;
    }
    return true;
}

// Synthetic ABI test deliberately keeps all four integer args and four scalar
// floating args live. Its before/after callbacks use C++ floating operations.
thread_local struct TestState {
    std::array<uint64_t, 4> returns{};
    unsigned depth{}, entered{}, returned{};
    void* after{};
    bool args_ok{true};
} test;
void test_before(Regs* regs) noexcept {
    test.args_ok = test.args_ok && regs->rcx == 11 && regs->rdx == 22 &&
                   regs->r8 == 33 && regs->r9 == 44;
    test.returns[test.depth++] = regs->ret;
    regs->ret = reinterpret_cast<uint64_t>(test.after);
    ++test.entered;
}
void test_after(uint64_t, uint64_t* slot) noexcept {
    *slot = test.returns[--test.depth];
    ++test.returned;
}
__declspec(noinline) uint64_t test_original(uint64_t a, uint64_t b, uint64_t c, uint64_t d,
                                          double e, double f, double g, double h) {
    volatile double sum = e + f + g + h;
    return a + 10 * b + 100 * c + 1000 * d + static_cast<uint64_t>(sum);
}
__declspec(noinline) double test_float_original(double a, double b, double c, double d) {
    volatile double sum = a + 2 * b + 3 * c + 4 * d;
    return sum;
}
void test_float_before(Regs* regs) noexcept {
    test.returns[test.depth++] = regs->ret;
    regs->ret = reinterpret_cast<uint64_t>(test.after);
    ++test.entered;
}
}

bool installed() noexcept { return hook_installed.load(std::memory_order_acquire); }
uint64_t applied_count() noexcept { return applied.load(std::memory_order_relaxed); }
uint64_t rejected_count() noexcept { return rejected.load(std::memory_order_relaxed); }
void clear() noexcept {
    std::lock_guard lock(pending_mutex);
    flow.clear();
    latch = {};
}
void set_enabled(bool value) noexcept {
    // Serialize transition and drain to avoid replaying old motion on resume.
    std::lock_guard lock(pending_mutex);
    if (enabled.exchange(value, std::memory_order_acq_rel) != value) {
        flow.clear();
        latch = {};
        stats = {};
    }
}
void set_zoom_scaling(bool value) noexcept { scale_zoom.store(value, std::memory_order_relaxed); }
void set_zoom_limit(float value) noexcept { zoom_limit.store(value, std::memory_order_relaxed); }
float last_zoom_scale() noexcept { return seen_scale.load(std::memory_order_relaxed); }
int targeting_mode(bool override_only) noexcept {
    const auto base = image_base.load(std::memory_order_acquire);
    int32_t mode{};
    if (!base || !read(base + kTargetingOverride, mode)) return -2;
    if (mode == -1 && !override_only && !read(base + kTargetingSetting, mode)) return -2;
    return mode >= -1 && mode <= 2 ? mode : -2;
}
void set_delay(double ms) noexcept { delay_ns.store(ms * 1e6, std::memory_order_relaxed); }
FrameStats frame_stats() noexcept { std::lock_guard lock(pending_mutex); return stats; }
void set_mark_look(bool value) noexcept { mark_look.store(value, std::memory_order_relaxed); }
bool pause_menu_open() noexcept {
    const uintptr_t base = image();
    if (!base) return false;
    for (auto rva : {kFrontend, kUserPause, kMenuPause}) { uint8_t flag = 0; if (read(base + rva, flag) && flag) return true; }
    return false;
}
bool game_stopped() noexcept {
    return pause_menu_open() || GetTickCount64() - last_look_ms.load(std::memory_order_relaxed) > 400;
}
const char* last_rejection() noexcept { return last_reject.load(std::memory_order_relaxed); }
uintptr_t image() noexcept { return image_base.load(std::memory_order_acquire); }
uint64_t camera_calls() noexcept { return look_calls.load(std::memory_order_relaxed); }
void submit(double yaw, double pitch, uint64_t at) noexcept {
    if (!enabled.load(std::memory_order_acquire) || !std::isfinite(yaw) ||
        !std::isfinite(pitch) || at == 0) return;
    std::lock_guard lock(pending_mutex);
    if (enabled.load(std::memory_order_acquire)) flow.add(yaw, pitch, at);
}

bool install(uintptr_t base, uint64_t size, uint32_t timestamp, std::string& reason) {
    if (installed()) {
        reason = "Native look hook already installed";
        return image_base.load() == base;
    }
    if (!base || size != kImageSize || timestamp != kTimestamp) {
        reason = "Unsupported game image: native gyro requires verified 1.0.2.1";
        return false;
    }
    IMAGE_DOS_HEADER dos{}; IMAGE_NT_HEADERS64 nt{};
    if (!read(base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
        static_cast<uint32_t>(dos.e_lfanew) > 0x100000 ||
        !read(base + dos.e_lfanew, nt) || nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt.OptionalHeader.SizeOfImage != size || nt.FileHeader.TimeDateStamp != timestamp) {
        reason = "Mapped PE image identity does not match the host target";
        return false;
    }
    if (!original_or_vodka_hook(base + kLookPull, reason)) return false;
    HMODULE self{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&install), &self)) {
        reason = "Could not pin native callback module for safe hook lifetime"; return false;
    }
    const auto mh = MH_Initialize();
    if (mh != MH_OK && mh != MH_ERROR_ALREADY_INITIALIZED) {
        reason = "MinHook initialization failed"; return false;
    }
    after_entry = executable(make_after(returned));
    // MinHook validates that both target and detour are executable. The
    // placeholder remains unreachable until after its final continuation is
    // filled and MH_EnableHook publishes the detour.
    auto code = make_before(entered, 0);
    hook_entry = executable(code);
    if (!after_entry || !hook_entry) {
        if (after_entry) VirtualFree(after_entry, 0, MEM_RELEASE);
        if (hook_entry) VirtualFree(hook_entry, 0, MEM_RELEASE);
        after_entry = hook_entry = nullptr;
        reason = "Could not allocate native input thunks"; return false;
    }
    const auto created = MH_CreateHook(reinterpret_cast<void*>(base + kLookPull), hook_entry, &trampoline);
    if (created != MH_OK) {
        VirtualFree(hook_entry, 0, MEM_RELEASE); hook_entry = nullptr;
        VirtualFree(after_entry, 0, MEM_RELEASE); after_entry = nullptr;
        reason = std::string("Native look trampoline rejected: ") + MH_StatusToString(created);
        return false;
    }
    code = make_before(entered, reinterpret_cast<uintptr_t>(trampoline));
    DWORD old{};
    if (!VirtualProtect(hook_entry, code.size(), PAGE_READWRITE, &old)) {
        MH_RemoveHook(reinterpret_cast<void*>(base + kLookPull));
        VirtualFree(hook_entry, 0, MEM_RELEASE); hook_entry = nullptr;
        VirtualFree(after_entry, 0, MEM_RELEASE); after_entry = nullptr;
        reason = "Could not finalize native input thunk"; return false;
    }
    std::memcpy(hook_entry, code.data(), code.size());
    if (!VirtualProtect(hook_entry, code.size(), PAGE_EXECUTE_READ, &old)) {
        MH_RemoveHook(reinterpret_cast<void*>(base + kLookPull));
        VirtualFree(hook_entry, 0, MEM_RELEASE); hook_entry = nullptr;
        VirtualFree(after_entry, 0, MEM_RELEASE); after_entry = nullptr;
        reason = "Could not make native input thunk executable"; return false;
    }
    FlushInstructionCache(GetCurrentProcess(), hook_entry, code.size());
    image_base.store(base, std::memory_order_release);
    const auto activated = MH_EnableHook(reinterpret_cast<void*>(base + kLookPull));
    if (activated != MH_OK) {
        image_base.store(0);
        MH_RemoveHook(reinterpret_cast<void*>(base + kLookPull));
        VirtualFree(hook_entry, 0, MEM_RELEASE); hook_entry = nullptr;
        VirtualFree(after_entry, 0, MEM_RELEASE); after_entry = nullptr;
        reason = std::string("Native look hook could not activate: ") + MH_StatusToString(activated);
        return false;
    }
    hook_installed.store(true, std::memory_order_release);
    reason = "Native look hook installed; stick and native camera processing preserved";
    return true;
}

void shutdown() noexcept {
    set_enabled(false);
    clear();
    // Deliberately keep the hook, trampoline and pinned module alive. Disabled
    // entered() immediately passes through, including through VODKA's hook.
}

bool self_test(std::string& reason) {
    if (installed()) { reason = "Self-test requires a separate offline process"; return false; }
    test = {};
    test.args_ok = true;
    std::array<void*, 7> allocated{};
    bool ok = false;
    do {
        allocated[0] = executable(make_after(test_after));
        test.after = allocated[0];
        allocated[1] = executable(make_before(test_before, reinterpret_cast<uintptr_t>(&test_original)));
        allocated[2] = executable(make_before(test_before, reinterpret_cast<uintptr_t>(allocated[1])));
        if (!allocated[0] || !allocated[1] || !allocated[2]) break;
        using Fn = uint64_t (*)(uint64_t,uint64_t,uint64_t,uint64_t,double,double,double,double);
        const auto got = reinterpret_cast<Fn>(allocated[2])(11,22,33,44,1.0,2.0,3.0,4.0);
        if (got != 47541 || !test.args_ok || test.entered != 2 || test.returned != 2 || test.depth) {
            reason = "Generated entry/return hook chain failed integer/stack ABI test"; break;
        }
        test.entered = test.returned = 0;
        allocated[3] = executable(make_before(test_float_before, reinterpret_cast<uintptr_t>(&test_float_original)));
        allocated[4] = executable(make_before(test_float_before, reinterpret_cast<uintptr_t>(allocated[3])));
        if (!allocated[3] || !allocated[4]) break;
        using FloatFn = double (*)(double,double,double,double);
        const double result = reinterpret_cast<FloatFn>(allocated[4])(1.25,2.25,3.25,4.25);
        if (result != 32.5 || test.entered != 2 || test.returned != 2 || test.depth) {
            reason = "Generated hook chain failed XMM argument/return ABI test"; break;
        }
        // Prove compatibility detection against both pristine code and the
        // exact existing VODKA entry-hook layout; reject an altered thunk.
        allocated[5] = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!allocated[5]) break;
        const auto fake_entry = reinterpret_cast<uintptr_t>(allocated[5]);
        std::memcpy(allocated[5], kLookBytes.data(), kLookBytes.size());
        std::string validation;
        if (!original_or_vodka_hook(fake_entry, validation)) {
            reason = "Pristine native look code recognition failed"; break;
        }
        auto runner_thunk = make_before(test_before, fake_entry + 8);
        runner_thunk.insert(runner_thunk.end() - 14, kLookBytes.begin(), kLookBytes.begin()+8);
        std::memcpy(reinterpret_cast<void*>(fake_entry + 512), runner_thunk.data(), runner_thunk.size());
        const int32_t offset = 512 - 5;
        auto* patch = reinterpret_cast<uint8_t*>(fake_entry);
        patch[0] = 0xe9; std::memcpy(patch + 1, &offset, 4);
        patch[5] = patch[6] = patch[7] = 0x90;
        if (!original_or_vodka_hook(fake_entry, validation)) {
            reason = "Existing VODKA look hook recognition failed: " + validation; break;
        }
        patch[20] ^= 1; // a changed body is another build
        if (original_or_vodka_hook(fake_entry, validation)) {
            reason = "Unrecognized modified look hook was not rejected"; break;
        }
        alignas(16) std::array<uint8_t, 0xa0> block{};
        const float stick_h = 0.12f, stick_p = -0.07f, sx = 0.5f, sy = 0.25f;
        std::memcpy(block.data(), &stick_h, 4); std::memcpy(block.data()+4, &stick_p, 4);
        std::memcpy(block.data()+0x30, &sx, 4); std::memcpy(block.data()+0x34, &sy, 4);
        if (!apply_block(reinterpret_cast<uintptr_t>(block.data()), {0.2,0.4}, true, 123, true)) break;
        float out_h{}, out_p{};
        std::memcpy(&out_h, block.data(),4); std::memcpy(&out_p,block.data()+4,4);
        uint32_t ms{}; std::memcpy(&ms,block.data()+0x90,4);
        if (std::abs(out_h - 0.22f) > 1e-6 || std::abs(out_p - 0.03f) > 1e-6 ||
            ms != 123 || block[0x94] != 1 || block[0x8f] != 0x3f) {
            reason = "Native additive stick/gyro and zoom scale test failed"; break;
        }
        const auto at = now_ns();
        set_delay(0);
        set_enabled(true);
        submit(0.01,0.02,at); submit(0.02,0.03,at + 1);
        const auto a = take_delta(0x10000, at + 2, 1);
        const auto b = take_delta(0x20000, at + 3, 1);
        const auto c = take_delta(0x20000, at + 4, 1);
        submit(0.5,0.6,at + 5);
        const auto stale = take_delta(0x30000, at + kStaleNs + 10, 1);
        submit(0.5,0.6,at + kStaleNs + 11);
        set_enabled(false); set_enabled(true);
        const auto resumed = take_delta(0x30000, at + kStaleNs + 12, 1);
        set_enabled(false);
        set_delay(26);
        if (std::abs(a.yaw - 0.03) > 1e-12 || a.yaw != b.yaw || c.yaw != 0 ||
            stale.yaw != 0 || resumed.yaw != 0) {
            reason = "Native queue accumulation/blend/stale/pause test failed"; break;
        }
        ok = true;
    } while (false);
    for (auto* page : allocated) if (page) VirtualFree(page, 0, MEM_RELEASE);
    if (ok) reason = "Passed nested hook ABI, VODKA detour guards, additive zoom, queue, stale, and pause tests";
    else if (reason.empty()) reason = "Native self-test allocation or block application failed";
    return ok;
}
}
