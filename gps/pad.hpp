#pragma once
#include <cstddef>
#include <functional>
#include <string>
#include <vector>
namespace gps {
// Plays on the DualSense's own sound device (by cable), mixed with whatever else plays there.
// Returns what happened; blocks until it has played.
std::string play(const std::vector<float>& four_channels);
// The same from a source asked for each stretch (four channels a frame); it ends by giving fewer
// frames than asked.
std::string stream(const std::function<size_t(float* out, size_t frames)>& source);
}
