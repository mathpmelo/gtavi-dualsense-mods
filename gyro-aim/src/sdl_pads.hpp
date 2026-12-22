#pragma once
#include "hardware.hpp"
namespace gyro {
// Other controllers whose gyro SDL can read: Switch Pro, Joy-Con, 8BitDo and other pads in Switch
// mode, and so on. Uses the SDL3.dll the game already runs, so that both share one connection to
// the controller. Without one, plugins\gyro-aim\SDL3.dll is tried.
class SdlPads {
public:
    SdlPads();
    ~SdlPads();
    // patience: how long to wait for the game to start SDL before doing it here.
    bool start(std::function<void(const Sample&)> callback, unsigned patience_ms = 20000);
    void stop();
    HardwareStatus status() const;
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};
}
