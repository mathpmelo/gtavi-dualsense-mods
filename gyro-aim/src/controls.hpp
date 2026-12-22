#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>
namespace gyro {
// While the menu is open its buttons must not also do something in the game. The game switches
// single actions off by name, for one frame at a time, so nothing can stay stuck. Sticks, LT and
// RT keep working: the settings are meant to be tried while aiming.
// Numbers are positions in the game's own action table (1.0.2.1, image + 0x6191240).
struct BlockedAction { uint32_t hash; bool related; }; // related: also what the game ties to it
constexpr uintptr_t action_table = 0x06191240;
constexpr int action_count = 858;
inline std::vector<BlockedAction> menu_actions(uintptr_t image) {
    std::vector<BlockedAction> out;
    if (!image) return out;
    std::array<uint32_t, action_count> table;
    std::memcpy(table.data(), reinterpret_cast<const void*>(image + action_table), sizeof(table));
    if (table[0] != 0x2417f471 || table[1] != 0x7f8d09b8 || table[6] != 0xa987235f) return out; // another build
    auto range = [&](int from, int to, bool related = false) { for (int i = from; i <= to; i++) out.push_back({table[i], related}); };
    // The menu buttons themselves: d-pad, A, B, X, Y, then LB and RB.
    range(380, 383); range(396, 399, true); range(425, 427, true); range(429, 432); range(433, 434, true);
    // On foot, without look 6-11, attack and aim 51-52, move 65-70, zoom 79-83, the other names
    // for aiming 87, 95, 99, 110 and whatever sits on LT and RT 151-152.
    range(0, 5); range(12, 50); range(53, 64); range(71, 78); range(84, 86); range(88, 94); range(96, 98);
    range(100, 109); range(111, 150); range(153, 153);
    range(168, 170, true); range(173, 174, true); range(177, 177, true); // lights, exit, handbrake, radio, horn
    range(308, 336); range(345, 347); range(362, 379);                   // melee, parachute, weapons, phone
    range(528, 547); range(550, 559); range(582, 613); range(830, 833); range(836, 836); range(845, 846); // people, emotes, items
    return out;
}
}
