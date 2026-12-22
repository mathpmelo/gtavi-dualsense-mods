#pragma once
#include <array>
#include <filesystem>
#include <string>

namespace gyro {
enum Setting { Mode, Overall, Horizontal, Vertical, Ads, Scope, ZoomScaling, Firing, Fpp, Tpp, Vehicle, OnFoot, Driving, Phone, SteadyButton, SteadyStyle,
    Sideways, RollStrength, TurnStrength, InvertX, InvertRoll, InvertY,
    Smoothness, Tremor, MotionThreshold, Smoothing, Acceleration, AccelThreshold,
    LockOn, LockTurn, AfterLockZoom, AfterLockSpeed, AfterLockVertical, TriggerThreshold, Ratchet, G7Raw, SettingCount };
struct SettingSpec { const char* key; const char* label; float initial, low, high, step; const char* choices; const char* help; };
inline constexpr std::array<SettingSpec, SettingCount> specs{{
 {"mode","Gyro",1,0,2,1,"Off|While Aiming|Always On","When moving the controller moves the camera."},
 {"sensitivity","Sensitivity",2.5f,0.1f,20,0.1f,nullptr,"Camera degrees for each degree you move the controller."},
 {"horizontal","Left / Right Speed",1,0.05f,5,0.05f,nullptr,"Multiplies left and right only."},
 {"vertical","Up / Down Speed",1,0.05f,5,0.05f,nullptr,"Multiplies up and down only."},
 {"ads","Aiming Speed",1,0.05f,5,0.05f,nullptr,"Multiplier while you aim with LT."},
 {"scope","Scope Speed",1,0.05f,5,0.05f,nullptr,"Extra multiplier when the view is zoomed 2x or more."},
 {"zoom_scaling","Slow Down With Zoom",2,0,2,1,"Off|Game|Automatic","Automatic: a target takes the same hand movement in any scope."},
 {"firing","Firing Speed",1,0.05f,5,0.05f,nullptr,"Multiplier while shooting, for recoil control."},
 {"fpp","First Person Speed",1,0.05f,5,0.05f,nullptr,"Multiplier in first person."},
 {"tpp","Third Person Speed",1,0.05f,5,0.05f,nullptr,"Multiplier in third person."},
 {"vehicle","Vehicle Speed",1,0,5,0.05f,nullptr,"Multiplier in vehicles. 0 turns gyro off there."},
 {"on_foot","Gyro While Aiming",0,0,3,1,"Every Aim|Touch Turns On|Touch Turns Off|Focus Mode","On foot and as a passenger. Touch: rest a finger on the touchpad, no need to press it."},
 {"driving","Gyro While Driving",0,0,4,1,"Focus Mode|Touch Touchpad|Hold Share|Whenever Armed|Off","At the wheel a weapon in the hand already counts as aiming, so something else has to start the gyro. Passengers aim as on foot."},
 {"phone","Phone Camera Speed",1,0,5,0.05f,nullptr,"Multiplier in the phone's camera, where gyro works without LT. 0 turns gyro off there."},
 {"steady_button","Phone: Freeze Button",1,0,5,1,"None|L2 / LT|L3|R3|Touchpad|Share","In the phone's camera, stops the gyro so the picture stays still. The stick still moves it."},
 {"steady_style","Phone: Freeze Style",0,0,1,1,"Hold|Press On / Off","Hold: still while the button is down. Press: once to freeze, once more to go on."},
 {"sideways","Left / Right Motion",0,0,2,1,"Roll + Turn|Roll Only|Turn Only","Roll: dip the left or right grip. Turn: swing the front of the controller left or right. Roll + Turn adds both together."},
 {"roll_strength","Roll Strength",1,0.05f,5,0.05f,nullptr,"How much rolling (dipping a grip) aims left and right."},
 {"turn_strength","Turn Strength",1,0.05f,5,0.05f,nullptr,"How much turning the controller flat aims left and right."},
 {"invert_x","Invert Left / Right",0,0,1,1,"Off|On","Swaps left and right for both roll and turn."},
 {"invert_roll","Invert Roll Only",0,0,1,1,"Off|On","Swaps left and right for roll, and leaves turn as it is."},
 {"invert_y","Invert Up / Down",0,0,1,1,"Off|On","Swaps up and down."},
 {"smoothness","Smooth Camera",2,0,2,1,"Off|Low|High","Evens out camera steps when the frame rate jumps. Low delays the gyro by 16 ms, High by 26 ms. Your aim ends in exactly the same place."},
 {"tremor","Steady Hands",4,0,20,0.5f,nullptr,"Calms hand shake in movements slower than this (degrees a second). Faster movements stay direct. 0 is off."},
 {"motion_threshold_dps","Dead Zone",0.15f,0,5,0.05f,nullptr,"Ignores movement slower than this (degrees a second)."},
 {"smoothing_ms","Extra Smoothing",0,0,100,5,nullptr,"Averages every movement over this many milliseconds. Steadier, but slower to react."},
 {"acceleration","Acceleration",1,1,4,0.1f,nullptr,"Fast movements turn further. 1.00 keeps everything even."},
 {"accel_threshold_dps","Acceleration Speed",90,5,360,5,nullptr,"Movement speed at which acceleration is full."},
 {"lock_on","On A Locked Target",0,0,2,1,"Break Free|Blend|Off","Break Free: lock on as usual, then move the controller to aim freely from there."},
 {"lock_turn","Break Free After",2.5f,0.5f,15,0.5f,nullptr,"Degrees you move the controller before the lock lets go."},
 {"after_lock_slow","Slow Down After Lock-On",0,0,1,1,"Off|On","The game zooms in when it locks on, and the gyro slows down with it. Off: full speed once you broke free. Long scopes still slow down."},
 {"after_lock_speed","Speed After Lock-On",1,0.05f,5,0.05f,nullptr,"Multiplier after you broke free from a lock, until you let go of LT."},
 {"after_lock_vertical","Up / Down After Lock-On",1,0.05f,5,0.05f,nullptr,"Extra multiplier for up and down only, to reach the legs or the head faster."},
 {"trigger_threshold","LT Start Point",0.1f,0.02f,0.95f,0.02f,nullptr,"How far LT goes down before gyro starts."},
 {"ratchet_button","Hold To Reposition",0,0,8,1,"None|Share|R3|L3|L4|R4|L5|R5|Touchpad","Hold this to move your hands without aiming."},
 {"g7_motion_mode","G7 Pro Motion Mode",1,0,1,1,"Off|On","GameSir G7 Pro only: switches the controller to the mode that sends gyro."}
}};
struct Settings {
 std::array<float, SettingCount> value{};
 std::array<float, 3> bias{}; // learned sensor drift, degrees per second
 uint32_t bias_for = 0x35371004; // the controller it was learned on
 Settings();
 float operator[](Setting k) const { return value[k]; }
 void set(int k, float v);
 bool load(const std::filesystem::path& path);
 bool save(const std::filesystem::path& path) const;
 std::string text(int k) const;
};
}
