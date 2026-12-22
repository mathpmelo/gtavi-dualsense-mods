// gps-test: the checks. gps-test left|right: six blinks on the controller.
#include "pad.hpp"
#include "route.hpp"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
using namespace gps;
static int failed;
static void check(bool ok, const char* what) { if (!ok) { failed++; std::printf("FAILED: %s\n", what); } }
static std::vector<Point> bend(double degrees, double radius) { // 100 m north, the bend, 100 m on
    std::vector<Point> r{{0, 0}, {0, 100}}; double x = 0, y = 100, h = 90; const int n = 12;
    for (int i = 0; i < n; i++) { h += degrees / n; const double s = radius * std::abs(degrees) / 57.29578 / n; x += s * std::cos(h / 57.29578); y += s * std::sin(h / 57.29578); r.push_back({float(x), float(y)}); }
    r.push_back({float(x + 100 * std::cos(h / 57.29578)), float(y + 100 * std::sin(h / 57.29578))}); return r;
}
int main(int argc, char** argv) {
    if (argc > 1) { CoInitializeEx(nullptr, COINIT_MULTITHREADED); const bool left = !std::strcmp(argv[1], "left");
        for (int i = 0; i < 6; i++) { const auto t = GetTickCount64(); const auto r = play(feel(pattern(fine, left), left, 1)); std::printf("%s, %llu ms\n", r.c_str(), (unsigned long long)(GetTickCount64() - t)); Sleep(DWORD(std::max<long long>(0, 950 - 80 * i - (long long)(GetTickCount64() - t)))); } return 0; }
    const std::vector<Point> left{{0, 0}, {0, 100}, {-100, 100}}, right{{0, 0}, {0, 100}, {100, 100}};
    auto t = next_turn(left, {1, 20}); check(t.found && t.angle > 80 && std::abs(t.distance - 80) < 8, "a left corner");
    t = next_turn(right, {-2, 50}); check(t.found && t.angle < -80 && std::abs(t.distance - 50) < 8, "a right corner");
    check(next_turn(bend(90, 10), {0, 0}).angle > 60 && next_turn(bend(-90, 10), {0, 0}).angle < -60, "rounded corners");
    check(!next_turn(bend(90, 120), {0, 0}).found, "a long bend is no turn");
    check(!next_turn(left, {-50, 100}).found && !next_turn(left, {200, 20}).found && !next_turn({}, {0, 0}).found && !next_turn({{0, 0}, {0, 0}, {0, 0}}, {0, 0}).found, "past it, off the route, no route");
    for (double kmh : {30., 80., 160.}) { // a drive up to the corner
        Indicator g; int blinks = 0; uint64_t ms = 1000, last = 0, gap = 0, first_gap = 0; double start = 0; bool good = true; const double v = kmh / 3.6; const std::vector<Point> road{{0, -400}, {0, 100}, {-100, 100}};
        for (double y = -400; y < 96; y += v * .04, ms += 40) { if (ms % 160 == 40) g.see(next_turn(road, {0, float(y)}), v, 5, ms); const auto b = g.tick(ms);
            if (b.on) { good &= b.left && b.first == !blinks; if (!blinks++) start = 100 - y; else { gap = ms - last; if (!first_gap) first_gap = gap; } last = ms; } }
        for (int i = 0; i < 20; i++, ms += 160) { g.see({}, v, 5, ms); good &= !g.tick(ms).on; } // taken: quiet
        check(good && blinks >= 5 && gap < first_gap && start > v * 4.3 && start < std::max(v * 5.5, 60.), "blinks up to the turn, faster, then stops"); }
    { Indicator g; g.see({true, 30, -90, {}}, 10, 5, 1000); const auto a = g.tick(1000); g.see({true, 30, 90, {}}, 10, 5, 1160); const auto b = g.tick(1160); check(a.on && !a.left && b.on && b.left && b.first, "the other side at once");
      g.see({true, 30, 90, {}}, 0, 5, 3000); check(!g.tick(3000).on, "standing still is quiet"); g.see({true, 30, 90, {}}, 10, 5, 4000); check(!g.tick(5000).on, "no news, no blinks"); }
    for (int style = 0; style < styles; style++) for (bool side : {true, false}) { const auto p = pattern(style, side); const auto s = feel(p, side, 1); double e[4]{}; float top = 0, end[4]{};
      for (size_t i = 0; i < s.size(); i++) { e[i % 4] += std::abs(s[i]); top = std::max(top, std::abs(s[i])); if (i + 4 * 2400 > s.size()) end[i % 4] = std::max(end[i % 4], std::abs(s[i])); }
      const int to = side ? 2 : 3, away = side ? 3 : 2; check(!e[0] && !e[1] && e[to] > 1.2 * e[away] && end[to] > 4 * end[away] && top > .5 && top <= 1 && s.size() / 4 < p.period * 48000, "every style ends on its side, before the next blink"); }
    { auto felt = [](double k) { double e = 0; for (float x : feel(pattern(fine, true), true, k)) e += x * x; return e; }; check(felt(1) > 1.5 * felt(.5) && felt(.75) > 1.2 * felt(.5) && felt(.5) > 3.5 * felt(.25) && felt(0) == 0 && [] { float top = 0; for (float x : feel(pattern(fine, true), true, .5)) top = std::max(top, std::abs(x)); return top > .99f; }(), "50 is the old 100 (a full sine), and each step up is felt"); }
    { const auto s = feel(pattern(fine, false), false, 1); bool only = true; for (size_t i = 0; i < s.size(); i++) only &= i % 4 == 3 || !s[i]; check(only, "fine: nothing on the other side"); }
    std::puts(failed ? "FAIL" : "PASS"); return failed;
}
