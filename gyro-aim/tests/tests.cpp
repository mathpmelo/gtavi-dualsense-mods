#include "flow.hpp"
#include "hardware.hpp"
#include "lock_break.hpp"
#include "motion.hpp"
#include "native_look.hpp"
#include <cmath>
#include <iostream>
#include <random>
using namespace gyro;
int checks = 0;
void check(bool b, const std::string& m) { checks++; if (!b) { std::cerr << "FAIL: " << m << '\n'; std::exit(1); } }
bool near(double a, double b, double e) { return std::abs(a - b) <= e; }
constexpr double rad = 3.14159265358979 / 180;
void put(uint8_t* p, int v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
MotionSample rest() { MotionSample s; s.timestamp_ns = 1'000'000'000; s.accel[1] = 9.80665; s.accel_valid = true; return s; }
int main() {
    // Packet decoding: 1000 counts are 70 deg/s; a turn about gravity must come out as pure yaw.
    uint8_t p[60]{}; Sample s;
    check(!decode_g7(p, 60, 1, s), "wrong report id"); p[0] = 0xe0; check(!decode_g7(p, 59, 1, s), "short report");
    p[51] = 8; put(p + 13, 1000); put(p + 21, 8192); p[55] = 255; p[53] = 2;
    check(decode_g7(p, 60, 1, s) && near(s.gyro[0] / rad, 70, 1e-6) && near(s.accel[1], 9.80665, 1e-6), "pitch scale and gravity");
    check(s.controls.left_trigger == 1 && s.controls.share && !s.controls.up && !s.controls.accept, "buttons");
    put(p + 13, 0); put(p + 15, int(1000 * std::cos(8.1 * rad))); put(p + 17, int(1000 * std::sin(8.1 * rad)));
    decode_g7(p, 60, 1, s); check(near(s.gyro[1] / rad, 70, .1) && near(s.gyro[2] / rad, 0, .1), "sensor tilt");

    // One second of a 45 deg/s movement about an axis of the room, controller level or pointing up.
    auto aim = [](Settings c, double front_up, double pitch_dps, double turn_dps, double roll_dps) {
        c.set(Overall, 1); c.set(Tremor, 0);
        Motion m; auto r = rest(); const double C = std::cos(front_up * rad), S = std::sin(front_up * rad);
        r.accel[1] = 9.80665 * C; r.accel[2] = 9.80665 * S; // gravity reaction seen by the tilted controller
        for (int i = 0; i < 60; i++) { r.timestamp_ns += 16'000'000; m.process(r, c, false); }
        // room axes (up, toward the player) in controller axes
        r.gyro[0] = pitch_dps * rad; r.gyro[1] = (turn_dps * C - roll_dps * S) * rad; r.gyro[2] = (turn_dps * S + roll_dps * C) * rad;
        Angles sum; for (int i = 0; i < 12; i++) { r.timestamp_ns += 16'000'000; auto a = m.process(r, c, false); sum.yaw += a.yaw / rad; sum.pitch += a.pitch / rad; }
        return sum; };
    const double one = 45 * .016 * 12;
    for (double tilt : {0., 35.}) {
        Settings both, roll, turn; roll.set(Sideways, 1); turn.set(Sideways, 2);
        const auto name = " with the front " + std::to_string(int(tilt)) + " deg up";
        auto a = aim(both, tilt, 45, 0, 0); check(near(a.pitch, one, .1) && near(a.yaw, 0, .1), "pitch" + name);
        a = aim(both, tilt, 0, 45, 0); check(near(a.yaw, one, .3) && near(a.pitch, 0, .1), "turn" + name);
        a = aim(both, tilt, 0, 0, 45); check(near(a.yaw, one, .3) && near(a.pitch, 0, .1), "left grip down aims left" + name);
        a = aim(both, tilt, 0, 45, 45); check(near(a.yaw, 2 * one, .5), "roll and turn add up" + name);
        a = aim(roll, tilt, 0, 45, 0); check(near(a.yaw, 0, .3), "roll only ignores turning" + name);
        a = aim(turn, tilt, 0, 0, 45); check(near(a.yaw, 0, .3), "turn only ignores rolling" + name);
    }
    { Settings c; c.set(RollStrength, 2); c.set(TurnStrength, .5f); auto a = aim(c, 0, 0, 45, 45); check(near(a.yaw, 2.5 * one, .5), "separate strengths");
      c.set(InvertRoll, 1); a = aim(c, 0, 0, 45, 45); check(near(a.yaw, -1.5 * one, .5), "invert roll only"); }
    { // Steady Hands: calms an 8 Hz shake, leaves a fast movement alone, loses no angle.
      auto shake = [&](float tremor) { Settings c; c.set(Overall, 1); c.set(Tremor, tremor); c.set(MotionThreshold, 0); Motion m; auto r = rest(); double peak = 0;
        for (int i = 0; i < 200; i++) { r.timestamp_ns += 16'000'000; r.gyro[0] = 1.5 * rad * std::sin(i * .016 * 8 * 6.2832); peak = std::max(peak, std::abs(m.process(r, c, false).pitch)); } return peak; };
      check(shake(4) < .45 * shake(0), "hand shake calmed");
      auto total = [&](double dps) { Settings c; c.set(Overall, 1); c.set(MotionThreshold, 0); Motion m; auto r = rest(); m.process(r, c, false); double sum = 0;
        for (int i = 0; i < 100; i++) { r.timestamp_ns += 16'000'000; r.gyro[0] = i < 50 ? dps * rad : 0; sum += m.process(r, c, false).pitch / rad; } return sum; };
      check(near(total(1), .8, .01) && near(total(60), 48, .01), "no angle lost"); }
    { Settings c; c.set(Overall, 2.5f); c.set(Tremor, 0); Motion m; auto r = rest(); m.process(r, c, false); r.gyro[1] = 10 * rad; r.timestamp_ns += 16'000'000;
      check(near(m.process(r, c, false).yaw / rad, 10 * .016 * 2.5, 1e-6), "sensitivity"); check(m.process(r, c, false).yaw == 0, "duplicate report");
      r.timestamp_ns += 500'000'000; check(m.process(r, c, false).yaw == 0, "gap"); }
    std::mt19937 rng(1); std::normal_distribution<double> noise(0, .08);
    { Settings c; Motion m; auto r = rest();
      for (int i = 0; i < 80; i++) { r.timestamp_ns += 16'000'000; for (int k = 0; k < 3; k++) r.gyro[k] = (1.5 + noise(rng)) * rad; m.process(r, c, true); }
      check(m.learned() && near(m.bias()[1], 1.5, .1), "drift learned on a table"); }
    { Settings c; Motion m; auto r = rest();
      for (int i = 0; i < 300; i++) { r.timestamp_ns += 16'000'000; r.gyro[1] = 1.5 * rad; m.process(r, c, false); }
      check(!m.learned(), "a slow turn while aiming is never drift"); }
    { Freeze f; check(!f.update(false, true, true) && !f.update(true, true, true) && !f.update(true, false, true) && f.update(true, true, true) && f.update(true, false, true)
          && !f.update(true, true, true), "freeze: press on, press off, not by a button already down");
      check(f.update(true, true, false) && !f.update(true, false, false), "freeze: hold"); f.update(true, true, true); check(!f.update(false, false, true) && !f.update(true, false, true), "freeze ends with the camera"); }
    check(phone_camera(13, 1) && phone_camera(14, 1), "the phone's cameras, back and front");
    check(!phone_camera(9, 1) && !phone_camera(14, 2) && !phone_camera(-1, 1) && !phone_camera(-1, -1), "not the phone in the hand, a photo just taken or no phone");
    { // The phone's camera: without LT, at its own speed; LT there is not aiming. 0 turns it off.
      Settings c; c.set(Vehicle, 0); c.set(Fpp, 3);
      auto p = purpose(c, true, false, false, true, false, true); check(p.active && !p.aiming && p.speed == 1, "phone without LT");
      p = purpose(c, true, true, false, true, true, false); check(p.active && !p.aiming && p.speed == 1, "phone with LT, in a vehicle");
      check(!purpose(c, false, false, false, true, false, false).active && !purpose(c, true, false, true, true, false, false).active, "phone held back");
      c.set(Phone, 0); check(!purpose(c, true, true, false, true, false, false).active, "phone off");
      p = purpose(c, true, true, false, false, false, true); check(p.active && p.aiming && p.speed == 3, "aiming as before");
      check(!purpose(c, true, false, false, false, false, false).active && !purpose(c, true, true, false, false, true, false).active, "no LT, vehicle off"); c.set(Phone, 1); c.set(Mode, 0);
      check(!purpose(c, true, false, false, true, false, false).active, "gyro off, phone too"); }
    { Settings c; check(int(c[Driving]) == 0 && driving_gyro(0, true, false, false) && !driving_gyro(0, false, true, true), "driving: focus mode alone, by default");
      check(driving_gyro(1, false, true, false) && !driving_gyro(1, true, false, true) && driving_gyro(2, false, false, true) && !driving_gyro(2, true, true, false)
          && driving_gyro(3, false, false, false) && !driving_gyro(4, true, true, true) && !driving_gyro(5, true, true, true), "driving: a button, as before, off");
      check(int(c[OnFoot]) == 0 && aiming_gyro(0, false, false) && aiming_gyro(1, false, true) && !aiming_gyro(1, true, false) && !aiming_gyro(2, true, true) && aiming_gyro(2, false, false)
          && aiming_gyro(3, true, false) && !aiming_gyro(3, false, true) && !aiming_gyro(4, true, true), "on foot: every aim, touch on, touch off, focus mode"); }
    { Settings c; check(mode_active(c, true, true, false) && !mode_active(c, true, false, false) && !mode_active(c, false, true, false) && !mode_active(c, true, true, true), "activation");
      auto path = std::filesystem::temp_directory_path() / L"gyro-aim-test.ini"; c.set(Overall, 3.3f); c.bias = {.5f, -1, 0};
      Settings d; check(c.save(path) && d.load(path) && near(d[Overall], 3.3, 1e-5) && near(d.bias[1], -1, 1e-5), "settings round trip"); std::filesystem::remove(path);
      c.set(Overall, 999); check(c[Overall] == 20, "clamp"); }
    { // Lock-on: waits, ignores shaky hands, opens on a real turn, resets with LT.
      LockBreak l; auto run = [&](double seconds, double yaw, bool locked, bool free_aim) { bool w = false; for (double t = 0; t < seconds; t += .016) w = l.update(true, locked, free_aim, yaw, 0, .016, 2.5); return w; };
      check(!run(.5, 40, false, false) && !l.wants_free_aim(), "no lock, no waiting");
      check(run(.15, 60, true, false) && !l.wants_free_aim(), "raising the controller keeps the lock");
      bool shaky = false; for (int i = 0; i < 600; i++) { l.update(true, true, false, i / 8 % 2 ? 12 : -12, 3, .016, 2.5); shaky |= l.wants_free_aim(); }
      check(!shaky, "hand shake keeps the lock");
      check(run(.25, 20, true, false) && l.wants_free_aim(), "a deliberate turn opens it");
      check(!run(.1, 20, true, true) && !l.wants_free_aim(), "gyro flows in free aim");
      check(std::abs(zoom_speed(1.87f, false) - 1 / 1.87f) < 1e-5 && zoom_speed(.9f, false) == 1, "before a lock the zoom slows as before");
      check(zoom_speed(1.87f, true) == 1 && zoom_speed(2.54f, true) == 1, "after a lock the aiming zoom costs no speed");
      check(std::abs(zoom_speed(6.6f, true) - 1 / 6.6f) < 1e-5 && zoom_speed(4, true) < 1 && zoom_speed(4, true) > zoom_speed(5, true), "long scopes stay slow, without a jump");
      l.update(false, true, false, 0, 0, .016, 2.5); check(run(.1, 20, true, false) && !l.wants_free_aim(), "the next LT locks again"); }
    { // Camera smoothness at recorded frame times (21-29 fps, uneven), a steady 60 deg/s turn.
      // Speed of every camera step against the time the game moved everything else in that frame.
      auto run = [](int way) {
        std::mt19937 g(7); std::normal_distribution<double> frame_ms(38, 9), late(3, 2), report(0, 1.6); std::uniform_real_distribution<double> lost(0, 1);
        Flow flow; SensorClock clock; double pending = 0, spread_from = 0, spread_to = 0; // pending..: the 0.2 way
        double game = 1e9, next = 1e9, sent = 0, got = 0, error = 0; int frames = 0; uint64_t arrived = 1;
        double last_game = game;
        for (int f = 0; f < 1500; f++) {
            game += std::clamp(frame_ms(g), 17., 75.) * 1e6;
            const double now = game + std::clamp(late(g), 0., 9.) * 1e6; // the camera runs a little into the frame
            while (next < now) {
                const uint64_t at = std::max(arrived + 1, uint64_t(next + report(g) * 1e6)); const bool ok = lost(g) > .01;
                if (ok) { const double deg = 60 * (way == 0 ? (arrived > 1 ? (at - arrived) * 1e-9 : .016) : .016); sent += deg;
                    if (way) flow.add(deg, 0, clock.stamp(at)); else { pending += deg; spread_from = double(at); spread_to = at + 16e6; }
                    arrived = at; }
                next += 16e6;
            }
            double step;
            if (way) step = flow.take(uint64_t(now), uint32_t(game * 1e-6), way == 2 ? 26e6 : 0).yaw;
            else { const double part = now >= spread_to ? 1 : std::max(0., (now - spread_from) / (spread_to - spread_from)); step = pending * part; pending -= step; }
            got += step;
            if (f > 5) { const double speed = step / ((game - last_game) * 1e-9) / 60 - 1; error += speed * speed; frames++; }
            last_game = game;
        }
        check(near(got, sent, 4), "no angle lost between reports and frames");
        return 100 * std::sqrt(error / frames); };
      const double before = run(0), direct = run(1), smooth = run(2);
      std::cout << "camera speed error per frame: 0.2.1 " << before << "%, Off " << direct << "%, High " << smooth << "%\n";
      check(smooth < before / 2, "High is at least twice as even as 0.2.1"); }
    std::string reason; check(native_look::self_test(reason), reason);
    std::cout << "PASS " << checks << " checks; " << reason << '\n';
}
