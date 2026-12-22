#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
namespace gyro {
// Windows hands reports over early or late and drops one now and then. This gives back the time at
// which each one was measured: from the controller's own clock if it has one, else from the fixed
// time between its reports (G7 Pro: 16 ms).
class SensorClock {
    double at = 0, offset = 0;
public:
    static constexpr double period = 16e6;
    uint64_t stamp(uint64_t arrival, uint64_t sensor = 0, uint64_t fixed = uint64_t(period)) {
        if (sensor || !fixed) {
            double t = double(arrival);
            if (sensor) {
                const double now = t - double(sensor);
                if (at == 0 || std::abs(now - offset) > 40e6) offset = now;
                else offset += 0.02 * (now - offset);
                t = double(sensor) + offset;
            }
            at = at == 0 || t < at - 100e6 ? t : std::max(at + 1000, t);
            return uint64_t(at);
        }
        const double gap = double(arrival) - at, steps = std::max(1., std::round(gap / period));
        if (at == 0 || gap < -period || steps > 6) at = double(arrival);
        else at += steps * period + 0.1 * (gap - steps * period);
        return uint64_t(at);
    }
};
// Turns sensor reports into one camera step per frame. Taking "whatever has arrived" gives uneven
// steps, because frames and reports run at different, uneven rates. Instead the path of the hand
// is kept, and every frame reads it at the game's own frame time, slightly in the past.
// The total angle is always exact: nothing is lost, doubled or averaged away.
class Flow {
    struct Point { double at, yaw, pitch; };
    std::array<Point, 64> ring{};
    size_t head = 0, count = 0;
    double frame = 0, wall = 0, read_at = 0, out_yaw = 0, out_pitch = 0;
    uint32_t engine = 0;
    const Point& point(size_t i) const { return ring[(head + i) % ring.size()]; } // 0 = oldest
    void push(Point p) {
        if (count == ring.size()) { head = (head + 1) % ring.size(); count--; }
        ring[(head + count++) % ring.size()] = p;
    }
public:
    struct Step { double yaw = 0, pitch = 0; };
    void clear() { *this = {}; }
    bool waiting() const { return count && (point(count - 1).yaw != out_yaw || point(count - 1).pitch != out_pitch); }
    double newest() const { return count ? point(count - 1).at : 0; }
    void add(double yaw, double pitch, uint64_t at) {
        const double t = double(at);
        if (count && t <= newest()) return; // never twice, never backwards
        const double from = t - SensorClock::period;
        const Point last = count ? point(count - 1) : Point{from, out_yaw, out_pitch};
        if (!count) push(last);
        else if (from > last.at + 8e6) push({from, last.yaw, last.pitch}); // after a pause the hand starts now
        push({t, last.yaw + yaw, last.pitch + pitch});
    }
    // delay 0: everything measured so far, at once.
    Step take(uint64_t now, uint32_t engine_ms, double delay) {
        const double t = double(now), real = t - wall, game = double(engine_ms - engine) * 1e6;
        if (frame == 0 || real > 250e6 || real < 0) frame = t;
        else {
            // The game's step is how far it moves everything else in this frame. In slow motion, or
            // if the clock stands still, real time counts.
            frame += game > 0.6 * real && game < 1.6 * real ? game : real;
            frame += 0.1 * (t - frame);
            if (std::abs(t - frame) > 40e6) frame = t;
        }
        wall = t;
        engine = engine_ms;
        if (!count) return {};
        double yaw = point(count - 1).yaw, pitch = point(count - 1).pitch;
        if (delay > 0) {
            read_at = std::max(read_at, frame - delay);
            size_t i = count;
            while (i > 0 && point(i - 1).at > read_at) i--;
            if (i == 0) { yaw = point(0).yaw; pitch = point(0).pitch; }
            else if (i < count) {
                const auto &a = point(i - 1), &b = point(i);
                const double k = (read_at - a.at) / (b.at - a.at);
                yaw = a.yaw + (b.yaw - a.yaw) * k;
                pitch = a.pitch + (b.pitch - a.pitch) * k;
            }
        }
        const Step step{yaw - out_yaw, pitch - out_pitch};
        out_yaw = yaw;
        out_pitch = pitch;
        return step;
    }
};
}
