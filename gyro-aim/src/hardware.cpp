// GameSir G7 Pro motion over Xbox GIP, in-process, without administrator rights.
//
// Verified on a real controller (3537:1004, Windows 10 19045):
//  - 3537:100A (XInput mode) carries no motion. The "gamesirapp" rumble sequence switches it to
//    its GIP session identity: 1004 (white Trimode dock), 1003 (cable), 106B (older dongle);
//    109B/109C are kept from the PadForge project.
//  - Without the 0F/F2 00 heartbeat the controller falls back to 100A after a few seconds.
//  - \\.\XboxGIP delivers the stream to the foreground process, so the game itself can read it.
// Protocol references: iStarTAC/PadForge-G7Pro-SDL-Launcher (zlib), Rayekkk/G7InputBridge and
// link007113/G7Bridge (MIT). Scale 1000/70 counts per deg/s and the 8.1 deg tilt: G7InputBridge.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <xinput.h>
#include "hardware.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

namespace gyro {
namespace {
constexpr GUID gip_interface{0x020bc73c, 0x0dca, 0x4ee3, {0x96, 0xd5, 0xab, 0x00, 0x6a, 0xda, 0x59, 0x38}};
constexpr DWORD ioctl_enumerate = 0x40001cd0;
constexpr uint16_t vendor_id = 0x3537, xinput_product = 0x100a;
constexpr uint16_t session_products[]{0x1004, 0x1003, 0x106b, 0x109b, 0x109c};
constexpr DWORD heartbeat_ms = 310, page = 4096;
constexpr double pi = 3.14159265358979323846;

uint64_t now_ns() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
bool session_product(uint16_t p) {
    return std::find(std::begin(session_products), std::end(session_products), p) != std::end(session_products);
}
int16_t le16(const uint8_t* p) { return int16_t(uint16_t(p[0]) | (uint16_t(p[1]) << 8)); }

struct Handle {
    HANDLE h{INVALID_HANDLE_VALUE};
    Handle() = default;
    explicit Handle(HANDLE value) : h(value) {}
    Handle(const Handle&) = delete;
    ~Handle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    bool ok() const { return h && h != INVALID_HANDLE_VALUE; }
};
#pragma pack(push, 1)
struct Header { uint64_t device; uint8_t command, flags, sequence, padding; uint32_t length, reserved; };
#pragma pack(pop)
static_assert(sizeof(Header) == 20);

// Present USB identities of the controller: which mode it is in now.
enum class Mode { absent, xinput, session };
Mode find_mode(uint16_t& product) {
    Mode mode = Mode::absent;
    for (int attempt = 0; attempt < 3; ++attempt) {
        constexpr ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR | CM_GETIDLIST_FILTER_PRESENT;
        ULONG count{};
        if (CM_Get_Device_ID_List_SizeW(&count, L"USB", flags) != CR_SUCCESS || count < 2) return mode;
        std::wstring ids(count + 256, L'\0');
        const auto rc = CM_Get_Device_ID_ListW(L"USB", ids.data(), ULONG(ids.size()), flags);
        if (rc == CR_BUFFER_SMALL) continue;
        if (rc != CR_SUCCESS) return mode;
        for (const wchar_t* id = ids.c_str(); *id; id += wcslen(id) + 1) {
            unsigned vid{}, pid{};
            if (swscanf_s(id, L"USB\\VID_%4x&PID_%4x\\", &vid, &pid) != 2 || vid != vendor_id) continue;
            if (wcslen(id) < 22 || id[21] != L'\\') continue; // the root device, not &MI_xx / &IG_xx
            if (session_product(uint16_t(pid))) { product = uint16_t(pid); return Mode::session; }
            if (pid == xinput_product) { product = uint16_t(pid); mode = Mode::xinput; }
        }
        return mode;
    }
    return mode;
}

bool finish(HANDLE device, OVERLAPPED& io, DWORD timeout) {
    DWORD bytes{};
    if (WaitForSingleObject(io.hEvent, timeout) != WAIT_OBJECT_0) {
        CancelIoEx(device, &io);
        GetOverlappedResult(device, &io, &bytes, TRUE);
        return false;
    }
    return GetOverlappedResult(device, &io, &bytes, FALSE) != 0;
}
} // namespace

bool decode_g7(const uint8_t* p, size_t size, uint64_t at, Sample& s) {
    if (!p || size != 60 || p[0] != 0xe0) return false;
    s = {};
    s.timestamp_ns = at;
    s.id = uint32_t(vendor_id) << 16 | 0x1004; // the same controller in every mode
    constexpr double rate = pi / 180.0 * 70.0 / 1000.0; // counts -> rad/s
    const double gx = le16(p + 13) * rate, gy = le16(p + 15) * rate, gz = le16(p + 17) * rate;
    // The gyro sits 8.1 degrees off the accelerometer about X.
    const double c = std::cos(8.1 * pi / 180), k = std::sin(8.1 * pi / 180);
    s.gyro[0] = gx;
    s.gyro[1] = gy * c + gz * k;
    s.gyro[2] = gz * c - gy * k;
    for (int i = 0; i < 3; ++i) s.accel[i] = le16(p + 19 + 2 * i) * 9.80665 / 8192.0;
    s.accel_valid = true;
    auto& b = s.controls;
    b.connected = true;
    b.left_trigger = p[55] / 255.0f;
    b.right_trigger = p[56] / 255.0f;
    const int hat = p[51] & 15;
    b.up = hat == 7 || hat == 0 || hat == 1;
    b.right = hat >= 1 && hat <= 3;
    b.down = hat >= 3 && hat <= 5;
    b.left = hat >= 5 && hat <= 7;
    b.calibrate = (p[51] & 0x10) != 0; // X
    b.accept = (p[51] & 0x20) != 0;    // A
    b.back = (p[51] & 0x40) != 0;      // B
    b.defaults = (p[51] & 0x80) != 0;  // Y
    b.lb = (p[52] & 1) != 0;
    b.rb = (p[52] & 2) != 0;
    b.menu = (p[52] & 0x20) != 0;
    b.left_stick = (p[52] & 0x40) != 0;
    b.right_stick = (p[52] & 0x80) != 0;
    b.share = (p[53] & 2) != 0;
    b.l4 = (p[53] & 8) != 0;
    b.r4 = (p[53] & 0x10) != 0;
    b.l5 = (p[54] & 1) != 0;
    b.r5 = (p[54] & 2) != 0;
    return true;
}

struct Hardware::Impl {
    std::function<void(const Sample&)> callback;
    std::thread worker;
    HANDLE stop{};
    std::atomic<bool> allow{true};
    std::atomic<uint64_t> last{};
    mutable std::mutex mutex;
    HardwareStatus status;
    Controls controls;

    void say(const std::string& text) { std::lock_guard lock(mutex); status.message = text; }
    bool wait(DWORD ms) { return WaitForSingleObject(stop, ms) == WAIT_OBJECT_0; }

    static bool foreground() {
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        return pid == GetCurrentProcessId();
    }

    // The sequence GameSir's own app sends through ordinary XInput rumble. The controller
    // re-enumerates as its session identity; it returns to 100A by itself when nobody listens.
    void request_session_mode() {
        wchar_t path[MAX_PATH]{};
        GetSystemDirectoryW(path, MAX_PATH);
        wcscat_s(path, L"\\xinput1_4.dll"); // full path: the game folder holds VISE's proxy of this name
        static HMODULE module = LoadLibraryW(path);
        if (!module) { say("Windows XInput is unavailable"); return; }
        auto get = reinterpret_cast<DWORD(WINAPI*)(DWORD, XINPUT_STATE*)>(GetProcAddress(module, "XInputGetState"));
        auto set = reinterpret_cast<DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*)>(GetProcAddress(module, "XInputSetState"));
        auto caps = reinterpret_cast<DWORD(WINAPI*)(DWORD, DWORD, XINPUT_CAPABILITIES*)>(GetProcAddress(module, "XInputGetCapabilities"));
        if (!get || !set || !caps) return;
        DWORD slot = 0, pads = 0;
        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
            XINPUT_STATE state{};
            if (get(i, &state) == ERROR_SUCCESS) { if (!pads) slot = i; ++pads; }
        }
        if (!pads) { say("G7 Pro receiver found; turn the controller on"); return; }
        if (pads > 1) { say("More than one Xbox controller is connected; unplug the others for gyro"); return; }
        say("Switching the G7 Pro to its motion mode");
        constexpr uint8_t sequence[][2]{{'g','a'},{0,0},{'m','e'},{0,0},{'s','i'},{0,0},{'r','a'},{0,0},{'p','p'},{0,0}};
        for (auto& pair : sequence) {
            XINPUT_VIBRATION v{WORD(pair[0] * 0x0101), WORD(pair[1] * 0x0101)};
            if (set(slot, &v) != ERROR_SUCCESS || wait(20)) break;
        }
        { std::lock_guard lock(mutex); ++status.mode_switches; }
    }

    struct Reads {
        HANDLE device;
        uint8_t* memory{};
        std::array<OVERLAPPED, 4> io{};
        std::array<HANDLE, 4> events{};
        std::array<bool, 4> pending{};
        explicit Reads(HANDLE d) : device(d) {
            memory = static_cast<uint8_t*>(VirtualAlloc(nullptr, 4 * page, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
            for (auto& e : events) e = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        }
        ~Reads() {
            CancelIoEx(device, nullptr);
            for (size_t i = 0; i < 4; ++i) {
                DWORD bytes{};
                if (pending[i]) GetOverlappedResult(device, &io[i], &bytes, TRUE);
                if (events[i]) CloseHandle(events[i]);
            }
            if (memory) VirtualFree(memory, 0, MEM_RELEASE);
        }
        bool ok() const { return memory && events[0] && events[1] && events[2] && events[3]; }
        bool queue(size_t i) {
            ResetEvent(events[i]);
            io[i] = {};
            io[i].hEvent = events[i];
            pending[i] = ReadFile(device, memory + i * page, page, nullptr, &io[i]) || GetLastError() == ERROR_IO_PENDING;
            return pending[i];
        }
    };

    bool heartbeat(HANDLE device, uint64_t target, uint8_t* buffer, HANDLE event) {
        const Header header{target, 0x0f, 0, 0, 0, 2, 0};
        std::memcpy(buffer, &header, sizeof(header));
        buffer[20] = 0xf2;
        buffer[21] = 0;
        OVERLAPPED io{};
        io.hEvent = event;
        ResetEvent(event);
        return (WriteFile(device, buffer, 22, nullptr, &io) || GetLastError() == ERROR_IO_PENDING) && finish(device, io, 1000);
    }

    // One connection to the GIP device; returns when it goes away, stalls or stop is set.
    void session(uint16_t product) {
        Handle device{CreateFileW(L"\\\\.\\XboxGIP", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | FILE_FLAG_NO_BUFFERING, nullptr)};
        if (!device.ok()) { say("Xbox GIP could not be opened (Windows error " + std::to_string(GetLastError()) + ")"); return; }
        Reads reads{device.h};
        Handle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        struct Page {
            uint8_t* p = static_cast<uint8_t*>(VirtualAlloc(nullptr, page, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
            ~Page() { if (p) VirtualFree(p, 0, MEM_RELEASE); }
        } output;
        if (!reads.ok() || !event.ok() || !output.p) return;
        for (size_t i = 0; i < 4; ++i) if (!reads.queue(i)) return;
        auto enumerate = [&] {
            OVERLAPPED io{};
            io.hEvent = event.h;
            ResetEvent(event.h);
            return (DeviceIoControl(device.h, ioctl_enumerate, nullptr, 0, nullptr, 0, nullptr, &io) ||
                    GetLastError() == ERROR_IO_PENDING) && finish(device.h, io, 1000);
        };
        if (!enumerate()) { say("Xbox GIP enumeration failed"); return; }
        ULONGLONG next_enumerate = GetTickCount64() + 300;
        { std::lock_guard lock(mutex); status.vendor = vendor_id; status.product = product; status.name = "GameSir G7 Pro"; ++status.generation; status.message = "G7 Pro found; waiting for motion data"; }
        uint64_t target{};
        ULONGLONG next_beat{}, progress = GetTickCount64(), beats_failed{};
        HANDLE waits[5]{reads.events[0], reads.events[1], reads.events[2], reads.events[3], stop};
        for (;;) {
            const DWORD result = WaitForMultipleObjects(5, waits, FALSE, 20);
            if (result == WAIT_OBJECT_0 + 4 || result == WAIT_FAILED) return;
            if (result < WAIT_OBJECT_0 + 4) {
                const size_t i = result - WAIT_OBJECT_0;
                DWORD bytes{};
                const bool good = GetOverlappedResult(device.h, &reads.io[i], &bytes, FALSE) != 0;
                reads.pending[i] = false;
                if (!good) { say("G7 Pro disconnected"); return; }
                const uint8_t* data = reads.memory + i * page;
                for (size_t at = 0; at + sizeof(Header) <= bytes;) {
                    Header h{};
                    std::memcpy(&h, data + at, sizeof(h));
                    if (h.length > bytes - at - sizeof(Header)) break;
                    const uint8_t* payload = data + at + sizeof(Header);
                    if (h.command == 2 && (h.flags & 0x20) && h.length >= 12) {
                        uint64_t arrival{}; uint16_t vid{}, pid{};
                        std::memcpy(&arrival, payload, 8);
                        std::memcpy(&vid, payload + 8, 2);
                        std::memcpy(&pid, payload + 10, 2);
                        if (vid == vendor_id && session_product(pid) && arrival == h.device) { target = arrival; next_beat = 0; }
                    } else if (target && h.device == target && h.command == 0x10) {
                        Sample sample{};
                        if (decode_g7(payload, h.length, now_ns(), sample)) {
                            progress = GetTickCount64();
                            last = sample.timestamp_ns;
                            {
                                std::lock_guard lock(mutex);
                                ++status.samples;
                                controls = sample.controls;
                                if (!status.has_gyro) { status.has_gyro = true; status.message = "Receiving real gyro data"; }
                            }
                            callback(sample);
                        }
                    }
                    at += sizeof(Header) + h.length;
                }
                if (!reads.queue(i)) { say("G7 Pro disconnected"); return; }
            }
            const auto now = GetTickCount64();
            if (target && now >= next_beat) {
                if (heartbeat(device.h, target, output.p, event.h)) beats_failed = 0;
                else {
                    const DWORD error = GetLastError();
                    const bool front = foreground();
                    // Windows may refuse this in the background. Only a refusal in front is a fault.
                    if (++beats_failed > (front ? 3u : 60u)) {
                        say(std::string("G7 Pro heartbeat refused ") + (front ? "in front" : "in the background") + " (Windows error " + std::to_string(error) + ")");
                        return;
                    }
                }
                next_beat = now + heartbeat_ms;
            }
            // A controller that has just re-appeared may miss the first question.
            if (!target && now >= next_enumerate) { enumerate(); next_enumerate = GetTickCount64() + 300; }
            // Windows pauses delivery while another program is in front; that is not a fault.
            if (!foreground()) progress = std::max(progress, now - 1000);
            if (now - progress > 3000) { say("G7 Pro sends no motion data; reconnecting"); return; }
        }
    }

    void run() {
        ULONGLONG last_switch{};
        while (!wait(0)) {
            uint16_t product{};
            switch (find_mode(product)) {
            case Mode::session:
                session(product);
                { std::lock_guard lock(mutex); status.has_gyro = false; controls = {}; }
                last = 0;
                if (wait(250)) return;
                break;
            case Mode::xinput:
                if (!allow) say("G7 Pro is in XInput mode; turn on 'G7 Pro motion mode'");
                else if (!foreground()) say("Waiting for the game window");
                else if (GetTickCount64() - last_switch > 4000) { request_session_mode(); last_switch = GetTickCount64(); }
                if (wait(250)) return;
                break;
            default:
                say("No controller with a gyro found");
                if (wait(1000)) return;
            }
        }
    }
};

Hardware::Hardware() : p_(std::make_unique<Impl>()) {}
Hardware::~Hardware() { stop(); }
bool Hardware::start(std::function<void(const Sample&)> callback) {
    if (!callback || p_->worker.joinable()) return false;
    p_->callback = std::move(callback);
    p_->stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!p_->stop) return false;
    p_->worker = std::thread([p = p_.get()] { p->run(); });
    return true;
}
void Hardware::allow_mode_switch(bool allowed) { p_->allow = allowed; }
void Hardware::stop() {
    if (p_->stop) SetEvent(p_->stop);
    if (p_->worker.joinable()) p_->worker.join();
    if (p_->stop) CloseHandle(p_->stop);
    p_->stop = nullptr;
}
Controls Hardware::controls() const { std::lock_guard lock(p_->mutex); return p_->controls; }
HardwareStatus Hardware::status() const {
    std::lock_guard lock(p_->mutex);
    auto s = p_->status;
    const auto at = p_->last.load();
    if (!at || now_ns() - at > 250'000'000) s.has_gyro = false;
    return s;
}
}
