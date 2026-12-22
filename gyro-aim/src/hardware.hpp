#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace gyro {
struct Controls {
    float left_trigger{}, right_trigger{};
    bool share{}, right_stick{}, left_stick{}, l4{}, r4{}, l5{}, r5{}, lb{}, rb{}, touchpad{}, connected{};
    bool touching{}; // a finger rests on the touchpad, pressed or not; no reason to change controllers
    bool up{}, down{}, left{}, right{}, accept{}, back{}, calibrate{}, defaults{}, menu{};
    bool any() const {
        return left_trigger > 0.2f || right_trigger > 0.2f || share || right_stick || left_stick || l4 || r4 || l5 || r5 || lb || rb
            || touchpad || up || down || left || right || accept || back || calibrate || defaults || menu;
    }
};
struct Sample {
    uint64_t timestamp_ns{};        // arrival
    uint64_t sensor_ns{};           // the controller's own clock, 0 without one
    uint64_t period_ns{16'000'000}; // fixed time between reports, 0 if there is none
    uint32_t id{};                  // vendor << 16 | product
    double gyro[3]{};  // x right (pitch up +), y up (turn left +), z toward player; rad/s
    double accel[3]{}; // same axes, m/s^2
    bool accel_valid{};
    Controls controls; // physical controls of the same packet
};
struct HardwareStatus {
    std::string message, name;
    uint16_t vendor{}, product{};
    uint64_t samples{}, generation{}, mode_switches{};
    bool has_gyro{};
};
// Reads the GameSir G7 Pro's own GIP telemetry from this process. The controller's ordinary
// input keeps going to the game untouched: nothing is consumed, remapped or emulated.
class Hardware {
public:
    Hardware();
    ~Hardware();
    Hardware(const Hardware&) = delete;
    Hardware& operator=(const Hardware&) = delete;
    // callback runs on the reader thread. focus_any: diagnostics outside the game.
    bool start(std::function<void(const Sample&)> callback);
    void allow_mode_switch(bool allowed);
    void stop();
    Controls controls() const;
    HardwareStatus status() const;
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};
// The 60-byte 0x10/E0 payload. Exposed for tests.
bool decode_g7(const uint8_t* payload, size_t size, uint64_t timestamp_ns, Sample& sample);
}
