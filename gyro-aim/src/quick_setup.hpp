#pragma once
#include "settings.hpp"
#include <algorithm>
#include <cmath>
namespace gyro {
// Sets the gyro up by showing it what "up" and "right" feel like. Works for any controller,
// including ones whose sensor is built in the wrong way round.
class QuickSetup {
public:
    enum Step { Off, Still, HoldUp, Up, HoldRight, Right, Done };
    void begin() { *this = {}; step_ = Still; }
    void cancel() { step_ = Off; }
    bool running() const { return step_ != Off; }
    Step step() const { return step_; }
    void accept() {
        if (step_ == HoldUp || step_ == HoldRight) { step_ = Step(step_ + 1); pitch = turn = roll = 0; }
        else if (step_ == Done) step_ = Off;
    }
    // Rates in degrees a second, before any inversion. True when the settings have changed.
    bool sample(bool calibrating, double pitch_rate, double turn_rate, double roll_rate, double dt, Settings& c) {
        pitch += pitch_rate * dt;
        turn += turn_rate * dt;
        roll += roll_rate * dt;
        if (step_ == Still && !calibrating) step_ = HoldUp;
        else if (step_ == Up && std::abs(pitch) >= up_angle) {
            c.set(InvertY, pitch < 0);
            step_ = HoldRight;
            return true;
        } else if (step_ == Right && std::abs(turn) + std::abs(roll) >= right_angle) {
            const double t = std::abs(turn), r = std::abs(roll);
            const bool both = std::min(t, r) > 0.4 * std::max(t, r), by_turn = both || t > r, by_roll = both || r >= t;
            c.set(Sideways, both ? 0.f : by_roll ? 1.f : 2.f);
            // Right is negative. "Invert Left / Right" covers both, "Invert Roll" comes on top of it.
            const bool flip = by_turn && turn > 0;
            c.set(InvertX, flip);
            c.set(InvertRoll, by_roll && (roll > 0) != flip);
            step_ = Done;
            return true;
        }
        return false;
    }
    const char* prompt() const {
        static const char* text[]{"",
            "1 of 3: Put the controller on a table and let go. It measures itself for a second.",
            "2 of 3: Hold the controller the way you play, then press A.",
            "2 of 3: Now move it the way you want to LOOK UP.",
            "3 of 3: Hold it the way you play again, then press A.",
            "3 of 3: Now move it the way you want to LOOK RIGHT. Roll it, turn it, or both.",
            "Done! Press A, then aim to try it. Too fast or slow? Change Sensitivity on the SPEED page."};
        return text[step_];
    }
    float progress() const {
        return float(std::min(1., step_ == Up ? std::abs(pitch) / up_angle : step_ == Right ? (std::abs(turn) + std::abs(roll)) / right_angle : step_ == Done ? 1. : 0.));
    }
private:
    static constexpr double up_angle = 15, right_angle = 20;
    Step step_ = Off;
    double pitch = 0, turn = 0, roll = 0;
};
}
