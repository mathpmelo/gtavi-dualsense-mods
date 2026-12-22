#include "motion.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
namespace gyro {
constexpr double degrees = 180 / std::numbers::pi;
Motion::Motion() { reset(); }
void Motion::reset() {
    fusion.Reset();
    fusion.SetCalibrationMode(GamepadMotionHelpers::CalibrationMode::Manual);
    previous = 0;
    smoothX = smoothY = calmX = calmY = yawRate = pitchRate = 0;
    still = {};
}
// Drift is the mean rate over half a second in which nothing moved: hands cannot hold a
// controller that still, and a deliberate slow turn never counts while the gyro is aiming.
void Motion::learn(const double (&dps)[3], double g, double dt, bool allowed) {
    if (!allowed && !forced) { still = {}; return; }
    if (!still.n) {
        still.accelLow = still.accelHigh = g;
        for (int i = 0; i < 3; i++) still.low[i] = still.high[i] = dps[i];
    }
    still.accelLow = std::min(still.accelLow, g);
    still.accelHigh = std::max(still.accelHigh, g);
    bool moved = still.accelHigh - still.accelLow > 0.03 || (!forced && std::abs(g - 1) > 0.08);
    for (int i = 0; i < 3; i++) {
        still.low[i] = std::min(still.low[i], dps[i]);
        still.high[i] = std::max(still.high[i], dps[i]);
        still.sum[i] += dps[i];
        moved |= still.high[i] - still.low[i] > (forced ? 2.0 : 0.8) || std::abs(dps[i]) > 10;
    }
    still.n++;
    still.seconds += dt;
    if (moved) { still = {}; return; }
    if (still.seconds < (forced ? 1.0 : 0.5) || still.n < 20) return;
    for (int i = 0; i < 3; i++) {
        const double mean = still.sum[i] / still.n;
        bias_[i] = float(forced || !learned_ ? mean : bias_[i] + 0.3 * (mean - bias_[i]));
    }
    learned_ = true;
    forced = false;
    still = {};
}
Angles Motion::process(const MotionSample& s, const Settings& cfg, bool allow_drift) {
    if (!s.timestamp_ns) return {};
    for (double v : s.gyro) if (!std::isfinite(v) || std::abs(v) > 100) return {};
    for (double v : s.accel) if (!std::isfinite(v) || std::abs(v) > 200) return {};
    if (!previous) { previous = s.timestamp_ns; return {}; }
    if (s.timestamp_ns <= previous) return {};
    const double dt = (s.timestamp_ns - previous) * 1e-9;
    previous = s.timestamp_ns;
    if (dt > 0.1) { smoothX = smoothY = calmX = calmY = 0; still = {}; return {}; }

    const double dps[3]{s.gyro[0] * degrees, s.gyro[1] * degrees, s.gyro[2] * degrees};
    const double g = std::hypot(s.accel[0], s.accel[1], s.accel[2]) / 9.80665;
    if (s.accel_valid) learn(dps, g, dt, allow_drift);
    const float pitch = float(dps[0] - bias_[0]), yaw = float(dps[1] - bias_[1]), roll = float(dps[2] - bias_[2]);
    fusion.ProcessMotion(pitch, yaw, roll, float(s.accel[0] / 9.80665), float(s.accel[1] / 9.80665),
                         float(s.accel[2] / 9.80665), float(dt));
    // Roll and turn are separated with gravity, so they stay what the hand does however far the
    // front of the controller points up. Pitch is always the controller's own.
    float gx = 0, gy = 0, gz = 0;
    fusion.GetGravity(gx, gy, gz);
    double uy = -gy, uz = -gz;
    if (!(std::hypot(gx, gy, gz) > 0.01)) { uy = s.accel[1]; uz = s.accel[2]; } // not settled yet
    const double length = std::hypot(uy, uz);
    if (length > 0.1 * std::hypot(uy, uz, double(gx))) { up[0] = uy / length; up[1] = uz / length; }
    const double turn = yaw * up[0] + roll * up[1], lean = roll * up[0] - yaw * up[1];
    const int sideways = int(cfg[Sideways]);
    const double x = pitch, y = (sideways != 1 ? turn * cfg[TurnStrength] : 0)
        + (sideways != 2 ? lean * cfg[RollStrength] * (cfg[InvertRoll] != 0 ? -1 : 1) : 0);
    yawRate = y;
    turnRate = turn;
    rollRate = lean;
    pitchRate = x;
    if (forced) return {};
    double h = y, v = x;
    const double speed = std::hypot(h, v), threshold = cfg[MotionThreshold];
    // Fade in over one more threshold instead of subtracting it, so real movement stays 1:1.
    const double gate = threshold <= 0 ? 1 : std::clamp((speed - threshold) / threshold, 0., 1.);
    h *= gate;
    v *= gate;
    // Slow movements go through a short average, fast ones past it; the sum stays exact.
    if (const double limit = cfg[Tremor]; limit > 0) {
        const double direct = std::clamp(2 * speed / limit - 1, 0., 1.), follow = -std::expm1(-dt / 0.06);
        calmX += (1 - direct) * h;
        calmY += (1 - direct) * v;
        h = direct * h + follow * calmX;
        v = direct * v + follow * calmY;
        calmX *= 1 - follow;
        calmY *= 1 - follow;
    } else calmX = calmY = 0;
    const double tau = cfg[Smoothing] * 0.001, alpha = tau > 0 ? -std::expm1(-dt / tau) : 1;
    smoothX += alpha * (h - smoothX);
    smoothY += alpha * (v - smoothY);
    const double acceleration = 1 + (cfg[Acceleration] - 1) * std::clamp(speed / double(cfg[AccelThreshold]), 0., 1.);
    const double scale = dt / degrees * cfg[Overall] * acceleration;
    return {smoothX * scale * cfg[Horizontal] * (cfg[InvertX] ? -1 : 1), smoothY * scale * cfg[Vertical] * (cfg[InvertY] ? -1 : 1)};
}
bool mode_active(const Settings& c, bool safe, bool aiming, bool ratchet) {
    if (!safe || ratchet) return false;
    const int mode = int(c[Mode]);
    return mode == 2 || (mode == 1 && aiming);
}
bool driving_gyro(int choice, bool focus, bool touching, bool share) {
    const bool on[]{focus, touching, share, true, false};
    return choice >= 0 && choice < 5 && on[choice];
}
bool aiming_gyro(int choice, bool focus, bool touching) {
    const bool on[]{true, touching, !touching, focus};
    return choice >= 0 && choice < 4 && on[choice];
}
Purpose purpose(const Settings& c, bool safe, bool aiming, bool ratchet, bool phone, bool vehicle, bool first_person) {
    const float speed = phone ? c[Phone] : c[first_person ? Fpp : Tpp] * (vehicle ? c[Vehicle] : 1);
    return {aiming && !phone, speed > 0 && mode_active(c, safe, aiming || phone, ratchet), speed};
}
}
