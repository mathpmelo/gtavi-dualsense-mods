#include "settings.hpp"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
namespace gyro {
Settings::Settings() { for (int i = 0; i < SettingCount; i++) value[i] = specs[i].initial; }
void Settings::set(int k, float v) {
    if (k < 0 || k >= SettingCount || !std::isfinite(v)) return;
    auto& s = specs[k];
    value[k] = std::clamp(v, s.low, s.high);
    if (s.choices) value[k] = std::round(value[k]);
}
bool Settings::load(const std::filesystem::path& p) {
    std::ifstream f(p);
    if (!f) return false;
    Settings fresh;
    std::string line;
    while (std::getline(f, line)) {
        const auto e = line.find('=');
        if (e == std::string::npos || line[0] == '#' || line[0] == ';') continue;
        auto key = line.substr(0, e);
        key.erase(0, key.find_first_not_of(" \t"));
        key.erase(key.find_last_not_of(" \t") + 1);
        if (key == "drift_controller") {
            try { fresh.bias_for = uint32_t(std::stoul(line.substr(e + 1), nullptr, 16)); } catch (...) {}
            continue;
        }
        float v{};
        try { v = std::stof(line.substr(e + 1)); } catch (...) { continue; }
        for (int k = 0; k < SettingCount; k++) if (key == specs[k].key) fresh.set(k, v);
        for (int k = 0; k < 3; k++)
            if (key == std::string("drift_") + "xyz"[k] && std::isfinite(v)) fresh.bias[k] = std::clamp(v, -10.f, 10.f);
    }
    *this = fresh;
    return true;
}
bool Settings::save(const std::filesystem::path& p) const {
    auto temp = p;
    temp += L".tmp";
    {
        std::ofstream f(temp, std::ios::trunc);
        if (!f) return false;
        f << "# Gyro Aim. Change these in game: pause menu > Gyro Aim, or F3.\n[gyro-aim]\n" << std::setprecision(6);
        for (int i = 0; i < SettingCount; i++) f << "# " << specs[i].help << '\n' << specs[i].key << '=' << value[i] << '\n';
        f << "# Learned while the controller lies still\n";
        for (int i = 0; i < 3; i++) f << "drift_" << "xyz"[i] << '=' << bias[i] << '\n';
        f << "drift_controller=" << std::hex << bias_for << '\n';
        f.flush();
        if (!f) return false;
    }
    return MoveFileExW(temp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}
std::string Settings::text(int k) const {
    if (k < 0 || k >= SettingCount) return {};
    if (auto c = specs[k].choices) {
        std::istringstream in(c);
        std::string v;
        for (int i = 0; i <= int(value[k]); i++) std::getline(in, v, '|');
        return v;
    }
    std::ostringstream s;
    s << std::fixed << std::setprecision(specs[k].step >= 1 ? 0 : 2) << value[k];
    return s.str();
}
}
