#pragma once
#include <windows.h>
namespace gyro {
// Windows turns controller buttons into the key codes 0xC3-0xDA for its own apps. If the controller
// reconnects while one is down, its release never comes and the key stays down for every program.
// VODKA then sees a key held all the time, and its button pictures flip between keyboard and
// controller. No desktop game uses these codes, so letting go of them is always right.
inline int release_stuck_pad_keys() {
    int released = 0;
    for (WORD vk = 0xC3; vk <= 0xDA; ++vk) {
        if (GetAsyncKeyState(vk) >= 0) continue;
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wVk = vk;
        in.ki.dwFlags = KEYEVENTF_KEYUP;
        released += SendInput(1, &in, sizeof(in)) == 1;
    }
    return released;
}
}
