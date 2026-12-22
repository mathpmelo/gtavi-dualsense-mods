#pragma once
#include "settings.hpp"
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable:4100)
#endif
#include <GamepadMotion.hpp>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#include <array>
#include <cstdint>
namespace gyro {
struct MotionSample { uint64_t timestamp_ns = 0; double gyro[3]{}, accel[3]{}; bool accel_valid = false; };
struct Angles { double yaw = 0, pitch = 0; };
// Sensor rates to camera angles. Works from the first samples: drift is learned in the background
// whenever the controller lies still, never demanded up front.
class Motion {
    GamepadMotion fusion;
    uint64_t previous = 0;
    double smoothX = 0, smoothY = 0, calmX = 0, calmY = 0;
    double up[2]{1, 0}; // gravity seen from the side of the controller: y, z
    std::array<float, 3> bias_{};
    struct Window { double low[3]{}, high[3]{}, sum[3]{}, accelLow = 0, accelHigh = 0, seconds = 0; int n = 0; } still;
    bool forced = false, learned_ = false;
    double yawRate = 0, pitchRate = 0, turnRate = 0, rollRate = 0;
    void learn(const double (&dps)[3], double g, double dt, bool allowed);
public:
    Motion();
    void reset(); // new connection: keeps the learned drift
    void calibrate() { forced = true; still = {}; }
    void cancel_calibration() { forced = false; still = {}; }
    void forget() { bias_ = {}; learned_ = false; } // another controller
    bool calibrating() const { return forced; }
    bool learned() const { return learned_; }
    const std::array<float, 3>& bias() const { return bias_; }
    void set_bias(const std::array<float, 3>& b) { bias_ = b; }
    double yaw_rate() const { return yawRate; }     // last sideways rate, roll and turn together, in deg/s, for the menu
    double pitch_rate() const { return pitchRate; }
    double turn_rate() const { return turnRate; } // the two parts, before strength and inversion
    double roll_rate() const { return rollRate; }
    Angles process(const MotionSample&, const Settings&, bool allow_drift = true);
};
bool mode_active(const Settings&, bool safe, bool aiming, bool ratcheting);
// The button that keeps the phone's picture still.
class Freeze {
    bool was_down = false, on = false;
public:
    bool update(bool phone, bool down, bool press_style) {
        if (!phone) { was_down = down; on = false; return false; } // held since before: not a press
        if (!press_style) on = down;
        else if (down && !was_down) on = !on;
        was_down = down;
        return on;
    }
};
// Whether the phone's camera is up, from the phone's state and mode as seen in play: state 9 is the
// phone in the hand, 13 the back camera, 14 the front one; mode 1 is the live picture, 2 comes after
// a photo. _IS_CELL_CAM_ACTIVE_FOR_PED stayed false through all of it.
constexpr bool phone_camera(int state, int mode) { return (state == 13 || state == 14) && mode == 1; }
// At the wheel the game reports aiming for as long as a weapon is out. Whether the gyro may run there.
bool driving_gyro(int choice, bool focus, bool touching, bool share);
// The same for aiming anywhere else.
bool aiming_gyro(int choice, bool focus, bool touching);
// What the gyro is for at this moment. The phone's camera needs no LT (there it is not aiming), and
// its speed replaces those of the view and the vehicle.
struct Purpose { bool aiming = false, active = false; float speed = 1; };
Purpose purpose(const Settings&, bool safe, bool aiming, bool ratcheting, bool phone, bool vehicle, bool first_person);
}
