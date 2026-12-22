#pragma once

#include <cstdint>
#include <string>

namespace gyro::native_look {
// Build-specific native input bridge. No camera replacement or virtual pad.
bool install(uintptr_t base, uint64_t image_size, uint32_t timestamp,
             std::string& reason);
bool installed() noexcept;
void set_enabled(bool enabled) noexcept;
void set_zoom_scaling(bool enabled) noexcept;
// Upper limit for the game's own zoom scale, from the measured field of view (1 = no limit).
void set_zoom_limit(float limit) noexcept;
float last_zoom_scale() noexcept; // the game's scale in the last look update
// Targeting mode: 0 lock-on, 1 assisted, 2 free aim; -1 in the override means "player's setting".
int targeting_mode(bool override_only) noexcept; // -2 when unreadable
// How far behind the hand the camera reads the path (see Flow). 0 = whatever has arrived.
void set_delay(double ms) noexcept;
// Camera frames since the gyro was switched on.
struct FrameStats { uint64_t frames = 0, game_clock = 0, last = 0; uint32_t engine = 0; double sum_ms = 0, longest_ms = 0; };
FrameStats frame_stats() noexcept;
uintptr_t image() noexcept; // the hooked game image, 0 without one
// Report gyro as a full look push, as VODKA's mouse does. Off while a target is locked.
void set_mark_look(bool enabled) noexcept;
const char* last_rejection() noexcept;
bool pause_menu_open() noexcept; // why motion was last withheld
// The pause menu is open. The game moves its camera every frame and stops doing so there (seen in
// play); the pause flags alone were never seen set.
bool game_stopped() noexcept;
uint64_t camera_calls() noexcept;      // look updates the game made, active or not
// Add integrated angular displacement. Positive yaw/pitch are positive RAGE
// heading/pitch. Timestamp is steady_clock::now().time_since_epoch() in ns.
// Hardware/space mapping and user inversion belong in the motion module.
void submit(double yaw_rad, double pitch_rad, uint64_t monotonic_ns) noexcept;
void clear() noexcept;
// Deactivates, clears all motion and leaves a pinned passthrough hook. Never
// frees code that a native thread may currently be executing or returning to.
void shutdown() noexcept;
uint64_t applied_count() noexcept;
uint64_t rejected_count() noexcept;
// Executes generated hook thunks against a synthetic function, including a
// nested pre-existing hook. Does not install into or launch the game.
bool self_test(std::string& reason);
}
