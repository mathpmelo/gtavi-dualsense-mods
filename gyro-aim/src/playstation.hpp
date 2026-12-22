#pragma once
#include "hardware.hpp"
namespace gyro {
enum class SonyPad { none, dualshock4, dualsense };
SonyPad sony_pad(uint16_t vendor, uint16_t product);
// Factory calibration: what one raw count means. The defaults are the nominal sensor scale, used
// for copies of the controllers that carry no calibration of their own.
struct SonyScale {
    double gyro[3]{1 / 16.384, 1 / 16.384, 1 / 16.384}; // degrees per second
    double accel[3]{1 / 8192., 1 / 8192., 1 / 8192.};   // g
    double accel_zero[3]{};
};
// paired: plus and minus of each axis side by side (everything except a wired DualShock 4).
SonyScale sony_calibration(const uint8_t* report, size_t size, bool paired);
// One input report. ticks is the controller's own clock, in its own units.
bool decode_sony(SonyPad, const uint8_t* report, size_t size, const SonyScale&, Sample&, uint32_t& ticks);

// Reads a DualSense or DualShock 4 next to the game, by cable or Bluetooth. It only listens: light
// bar, rumble and triggers stay with whoever drives them.
class PlayStation {
public:
    PlayStation();
    ~PlayStation();
    bool start(std::function<void(const Sample&)> callback);
    void stop();
    HardwareStatus status() const;
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};
}
