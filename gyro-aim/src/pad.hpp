#pragma once
#include <string>
// The PAD page: settings of the DualSense mods that sit beside this one (dualsense-speaker in the
// launcher's mods folder, dualsense-gps in plugins). Each mod keeps working on its own; this page
// only writes their settings files, which they read again by themselves, and for the GPS also the
// process environment it watches. A mod that is not loaded shows as not installed.
namespace gyro::pad {
enum Row { Volume, PoliceVolume, PhoneVolume, PhoneOn, PoliceOn, OnMap, TestSpeaker, GpsStyle, GpsStrength, TestGps, Count };
struct Spec { const char* label; float initial, low, high, step; const char* choices; const char* help; };
const Spec& spec(int row);
bool button(int row);
bool installed(int row);
float value(int row);
std::string text(int row);
std::string initial_text(int row);
// dir: -1 left, +1 right, 0 A (a button runs, a number goes back to how it came).
void change(int row, int dir);
// Reads the files again (they may have been edited by hand); cheap enough once a second.
void refresh();
}
