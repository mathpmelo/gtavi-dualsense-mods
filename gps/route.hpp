// The next turn of a GPS route, and how it feels in the hands. No game or Windows code here.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>
namespace gps {
struct Point { float x = 0, y = 0, z = 0; }; // x east, y north, metres
struct Place { size_t segment = 0; double t = 0, off = 1e9; }; // on the route, and how far from it
inline Place nearest(const std::vector<Point>& r, Point p) {
    Place best;
    for (size_t i = 0; i + 1 < r.size(); i++) {
        const double dx = r[i + 1].x - r[i].x, dy = r[i + 1].y - r[i].y, n = dx * dx + dy * dy;
        const double t = n > 0 ? std::clamp(((p.x - r[i].x) * dx + (p.y - r[i].y) * dy) / n, 0., 1.) : 0;
        const double off = std::hypot(std::hypot(r[i].x + dx * t - p.x, r[i].y + dy * t - p.y), (r[i].z - p.z) * .5);
        if (off < best.off) best = {i, t, off};
    }
    return best;
}
struct Turn { bool found = false; double distance = 0, angle = 0; Point at; }; // angle in degrees, left positive
// A turn is 40 degrees or more within 24 m of road: a junction or a hairpin, not a bend.
inline Turn next_turn(const std::vector<Point>& r, Point p, double range = 260) {
    constexpr double step = 3, limit = 40; constexpr size_t window = 8;
    const auto from = nearest(r, p);
    if (r.size() < 2 || from.off > 30) return {};
    std::vector<Point> way; // the road ahead, a point every 3 m
    double carry = 0, length = 0;
    for (size_t i = from.segment; i + 1 < r.size() && length < range + 60; i++) {
        Point a = r[i]; const Point b = r[i + 1];
        if (i == from.segment) a = {float(a.x + (b.x - a.x) * from.t), float(a.y + (b.y - a.y) * from.t), a.z};
        const double n = std::hypot(b.x - a.x, b.y - a.y);
        for (; carry <= n && n > 0; carry += step) way.push_back({float(a.x + (b.x - a.x) * carry / n), float(a.y + (b.y - a.y) * carry / n), a.z});
        carry -= n; length += n;
    }
    std::vector<double> bend; // the heading's change at each point
    for (size_t i = 1; i + 1 < way.size(); i++) {
        const double ax = way[i].x - way[i - 1].x, ay = way[i].y - way[i - 1].y, bx = way[i + 1].x - way[i].x, by = way[i + 1].y - way[i].y;
        bend.push_back(std::atan2(ax * by - ay * bx, ax * bx + ay * by) * 57.29578);
    }
    for (size_t i = 0; i < bend.size() && i * step < range; i++) {
        double sum = 0;
        for (size_t k = i; k < std::min(i + window, bend.size()); k++) sum += bend[k];
        if (std::abs(sum) < limit) continue;
        // Its middle: where half of the turning is done, taking in what is left of it.
        double all = 0, done = 0; size_t end = i;
        while (end < bend.size() && end < i + 2 * window) all += bend[end++];
        if (all * sum <= 0) { all = sum; end = std::min(i + window, bend.size()); }
        size_t m = i;
        for (; m + 1 < end && std::abs(done += bend[m]) < std::abs(all) / 2; m++) {}
        return {true, (m + 1) * step, all, way[m + 1]};
    }
    return {};
}
// A car's indicator: blinks from some seconds before a turn until it is taken, faster as it nears.
struct Blink { bool on = false, left = false, first = false; double closeness = 0; }; // closeness: 0 far, 1 there
class Indicator {
    Turn turn; double speed = 0, early = 0; uint64_t seen = 0, next = 0; bool running = false, fresh = false;
public:
    void see(const Turn& t, double metres_per_second, double early_seconds, uint64_t ms) {
        const double reach = std::clamp(metres_per_second * early_seconds, 45., 220.);
        const bool same = running && t.found && (t.angle > 0) == (turn.angle > 0); // once on, a little slack
        const bool on = t.found && metres_per_second > 1.5 && t.distance <= reach * (same ? 1.25 : 1);
        if (on && !same) { next = ms; fresh = true; }
        running = on; turn = t; speed = metres_per_second; early = reach; seen = ms;
    }
    Blink tick(uint64_t ms, double period = .6) { // seconds between blinks, there
        if (!running || ms < next || ms - seen > 600) return {};
        const double closeness = std::clamp(1 - (turn.distance - 12) / std::max(early - 12, 1.), 0., 1.);
        const bool first = fresh; fresh = false;
        next = ms + uint64_t(1000 * period * (1.6 - .6 * closeness));
        return {true, turn.angle > 0, first, closeness};
    }
};
// The ways a blink can feel; the numbers are the settings' and the README's, less one.
enum Style { arrow, knock, sweep, rhythm, fine, trigger_style, fine_walk, fine_sweep, deep_sweep, styles };
// One piece of a blink: seconds, and how strong on the side to turn to and on the other, start to end.
struct Piece { double at, length, target0, target1, other0, other1, hertz; };
struct Pattern { std::vector<Piece> pieces; double period = .7; };
inline Pattern pattern(int style, bool left) {
    switch (style) {
    case arrow: if (left) return {{{0, .05, 0, 0, .3, .3, 70}, {.07, .05, .4, .4, .2, .2, 70}, {.14, .24, 1, 1, 0, 0, 70}}};
        return {{{0, .05, 0, 0, .3, .3, 70}, {.07, .05, .4, .4, .2, .2, 70}, {.14, .085, 1, 1, 0, 0, 70}, {.295, .085, 1, 1, 0, 0, 70}}};
    case knock: return {{{0, .07, 1, 1, 0, 0, 70}}, .35};
    case sweep: return {{{0, .6, 0, 1, .7, 0, 70}}, .85};
    case rhythm: if (left) return {{{0, .42, 1, 1, 0, 0, 70}}};
        return {{{0, .09, 1, 1, 0, 0, 70}, {.2, .09, 1, 1, 0, 0, 70}}};
    case fine_walk: return {{{0, .05, 0, 0, .8, .8, 220}, {.11, .05, .45, .45, .45, .45, 220}, {.22, .05, 1, 1, 0, 0, 220}, {.32, .05, 1, 1, 0, 0, 220}}, .62};
    case fine_sweep: return {{{0, .28, 0, .8, .7, 0, 220}, {.33, .05, 1, 1, 0, 0, 220}, {.43, .05, 1, 1, 0, 0, 220}}, .75};
    case deep_sweep: return {{{0, .3, 0, .7, .6, 0, 70}, {.33, .05, 1, 1, 0, 0, 220}, {.43, .05, 1, 1, 0, 0, 220}}, .75};
    default: return {{{0, .05, 1, 1, 0, 0, 220}, {.1, .05, 1, 1, 0, 0, 220}}, .45}; // fine: the one that won the blind test
    }
}
// The blinks, interleaved, on channels 3 and 4 of the pad. The last is cut where it ends.
inline std::vector<float> feel(const Pattern& p, bool left, double strength, int times = 1, int rate = 48000) {
    double end = 0; for (const auto& b : p.pieces) end = std::max(end, b.at + b.length);
    std::vector<float> out((size_t((p.period * (times - 1) + end) * rate) + 1) * 4);
    // Up to .5 a plain sine whose peak grows to full (what 1 used to be). Above, the peak stays full and
    // the wave fills out toward a square, so 1 gives the motors all they take: headroom past the old top.
    // Only the wave's form changes, not how strong one side is against the other.
    const double s = std::clamp(strength, 0., 1.), k = std::min(1., 2 * s), drive = std::max(0., 8 * (s - .5)), full = std::tanh(drive);
    const auto wave = [&](double x) { return drive < 1e-3 ? x : std::tanh(drive * x) / full; };
    for (int n = 0; n < times; n++) for (const auto& b : p.pieces) for (int i = 0; i < int(b.length * rate); i++) {
        const double t = double(i) / rate, w = t / b.length, edge = std::min({1., t / .003, (b.length - t) / .012}), v = k * edge * wave(std::sin(6.2831853 * b.hertz * t));
        const size_t f = (size_t((n * p.period + b.at) * rate) + i) * 4;
        if (f + 3 >= out.size()) break;
        out[f + (left ? 2 : 3)] = float(v * (b.target0 + (b.target1 - b.target0) * w)); out[f + (left ? 3 : 2)] = float(v * (b.other0 + (b.other1 - b.other0) * w));
    }
    return out;
}
}
