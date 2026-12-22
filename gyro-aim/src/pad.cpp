#include "pad.hpp"
#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <vector>
namespace gyro::pad {
namespace {
constexpr std::array<Spec, Count> specs{{
 {"Speaker Volume", 30, 0, 100, 5, nullptr, "How loud the controller's speaker plays the phone, calls and the police radio."},
 {"Police Radio Volume", 100, 0, 200, 10, nullptr, "Police radio against the speaker volume. 100 is the normal mix: the radio, quiet in the game, is already raised there. Loud parts are rounded off, not cut."},
 {"Phone Volume", 100, 0, 200, 10, nullptr, "Ringing, messages and calls against the speaker volume. 100 is the normal mix."},
 {"Phone On Speaker", 1, 0, 1, 1, "Off|On", "The phone's sounds and calls come out of the controller."},
 {"Police On Speaker", 1, 0, 1, 1, "Off|On", "The police dispatcher's radio comes out of the controller."},
 {"Speaker On Map", 0, 0, 1, 1, "Off|On", "Off: the speaker stays silent while the map is open, where its sounds buzz in the hand."},
 {"Test Speaker", 0, 0, 0, 0, nullptr, "Press A: two short tones on the controller's speaker, at the volume above."},
 {"GPS Vibration", 5, 0, 9, 1, "Off|Arrow|Knock|Sweep|Rhythm|Fine Taps|Trigger|Fine Walk|Fine Sweep|Deep Sweep", "How a GPS turn feels in the hands, on the side to turn to. Felt once at once when you change it."},
 {"GPS Strength", 50, 0, 100, 5, nullptr, "How strong the GPS turn vibration is. 50 is a full plain wave; above it the wave fills out and hits harder, up to the most the motors take at 100."},
 {"Test GPS Vibration", 0, 0, 0, 0, nullptr, "Press A: a left turn, then a right turn, as you would feel them while driving."},
}};
std::mutex mutex;
std::array<float, Count> values = [] { std::array<float, Count> v{}; for (int i = 0; i < Count; i++) v[i] = specs[i].initial; return v; }();
int tests = 0;
bool speaker_row(int r) { return r <= TestSpeaker; }
std::filesystem::path beside(const wchar_t* module) {
    const HMODULE m = GetModuleHandleW(module);
    if (!m) return {};
    wchar_t path[2048]{};
    const DWORD n = GetModuleFileNameW(m, path, 2048);
    if (!n || n >= 2048) return {};
    return std::filesystem::path(path).replace_extension(L".ini");
}
std::filesystem::path speaker_ini() { return beside(L"dualsense-speaker.dll"); }
std::filesystem::path gps_ini() { return beside(L"dualsense-gps.asi"); }
const char* speaker_key(int r) {
    switch (r) {
    case Volume: return "volume"; case PoliceVolume: return "police_volume"; case PhoneVolume: return "phone_volume";
    case PhoneOn: return "phone"; case PoliceOn: return "police"; case OnMap: return "on_map"; case TestSpeaker: return "test";
    default: return nullptr;
    }
}
std::string trim(std::string s) {
    s.erase(0, s.find_first_not_of(" \t\r"));
    s.erase(s.find_last_not_of(" \t\r") + 1);
    return s;
}
float parse(const std::string& v, float otherwise) {
    std::string l = v;
    std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (l == "on" || l == "yes" || l == "true" || l == "sim") return 1;
    if (l == "off" || l == "no" || l == "false" || l == "nao") return 0;
    try { return std::stof(l); } catch (...) { return otherwise; }
}
void read_speaker() {
    const auto path = speaker_ini();
    std::ifstream f(path);
    if (path.empty() || !f) return;
    std::string line;
    while (std::getline(f, line)) {
        line = line.substr(0, line.find_first_of("#;"));
        const auto e = line.find('=');
        if (e == std::string::npos) continue;
        const auto key = trim(line.substr(0, e)), v = trim(line.substr(e + 1));
        for (int r = 0; r < TestSpeaker; r++)
            if (key == speaker_key(r)) values[r] = std::clamp(parse(v, specs[r].initial), specs[r].low, specs[r].high);
        if (key == "test") tests = std::max(tests, int(parse(v, 0)));
    }
}
// Replaces the key's line, or adds one; the rest of the file (its comments too) stays.
void write_speaker(const char* key, const std::string& v) {
    const auto path = speaker_ini();
    if (path.empty()) return;
    std::vector<std::string> lines;
    { std::ifstream f(path); std::string l; while (std::getline(f, l)) lines.push_back(l); }
    bool done = false;
    for (auto& l : lines) {
        const auto e = l.find('=');
        if (e == std::string::npos || l.find_first_of("#;") < e) continue;
        if (trim(l.substr(0, e)) == key) { l = std::string(key) + " = " + v; done = true; break; }
    }
    if (!done) lines.push_back(std::string(key) + " = " + v);
    auto temp = path; temp += L".tmp";
    { std::ofstream f(temp, std::ios::trunc); for (auto& l : lines) f << l << '\n'; }
    MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}
void read_gps() {
    const auto path = gps_ini();
    if (path.empty()) return;
    char v[16]{};
    // What the menu said last, in this process, comes before the file.
    values[GpsStyle] = float(std::clamp(GetEnvironmentVariableA("DUALSENSE_GPS_STYLE", v, 16) ? std::atoi(v) : int(GetPrivateProfileIntW(L"gps", L"style", 5, path.c_str())), 0, 9));
    values[GpsStrength] = float(std::clamp(GetEnvironmentVariableA("DUALSENSE_GPS_STRENGTH", v, 16) ? std::atoi(v) : int(GetPrivateProfileIntW(L"gps", L"strength", 50, path.c_str())), 0, 100));
}
void write_gps(const wchar_t* key, const char* env, int v) {
    const auto path = gps_ini();
    if (path.empty()) return;
    const auto text = std::to_wstring(v);
    WritePrivateProfileStringW(L"gps", key, text.c_str(), path.c_str());
    SetEnvironmentVariableA(env, std::to_string(v).c_str());
}
std::string number(float v, float step) {
    char t[32];
    std::snprintf(t, sizeof(t), step >= 1 ? "%.0f" : "%.2f", v);
    return t;
}
}
const Spec& spec(int r) { return specs[std::clamp(r, 0, Count - 1)]; }
bool button(int r) { return r == TestSpeaker || r == TestGps; }
bool installed(int r) { return !(speaker_row(r) ? speaker_ini() : gps_ini()).empty(); }
float value(int r) { std::lock_guard lock(mutex); return values[std::clamp(r, 0, Count - 1)]; }
std::string text(int r) {
    if (r < 0 || r >= Count) return {};
    if (!installed(r)) return "Not Installed";
    if (button(r)) return {};
    const auto& s = specs[r];
    const float v = value(r);
    if (s.choices) {
        std::istringstream in(s.choices);
        std::string c;
        for (int i = 0; i <= int(v); i++) std::getline(in, c, '|');
        return c;
    }
    return number(v, s.step) + (r == PoliceVolume || r == PhoneVolume ? "%" : "");
}
std::string initial_text(int r) {
    const auto& s = specs[std::clamp(r, 0, Count - 1)];
    return number(s.initial, s.step) + (r == PoliceVolume || r == PhoneVolume ? "%" : "");
}
void change(int r, int dir) {
    if (r < 0 || r >= Count || !installed(r)) return;
    std::lock_guard lock(mutex);
    const auto& s = specs[r];
    if (r == TestSpeaker) { write_speaker("test", std::to_string(++tests)); return; }
    if (r == TestGps) {
        char v[16]{};
        const int n = (GetEnvironmentVariableA("DUALSENSE_GPS_TEST", v, 16) ? std::atoi(v) : 0) + 1;
        SetEnvironmentVariableA("DUALSENSE_GPS_TEST", std::to_string(n).c_str());
        return;
    }
    float v = values[r];
    if (s.choices) { v += dir < 0 ? -1.f : 1.f; if (v > s.high) v = s.low; if (v < s.low) v = s.high; }
    else if (dir == 0) v = s.initial;
    else v = std::clamp(std::round((v + dir * s.step) / s.step) * s.step, s.low, s.high);
    values[r] = v;
    if (speaker_row(r)) write_speaker(speaker_key(r), s.choices ? (v != 0 ? "on" : "off") : number(v, s.step));
    else if (r == GpsStyle) write_gps(L"style", "DUALSENSE_GPS_STYLE", int(v));
    else if (r == GpsStrength) write_gps(L"strength", "DUALSENSE_GPS_STRENGTH", int(v));
}
void refresh() {
    std::lock_guard lock(mutex);
    read_speaker();
    read_gps();
}
}
