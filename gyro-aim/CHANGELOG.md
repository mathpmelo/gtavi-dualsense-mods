# Changes

This is GyroVI 0.4.2 by caitlynfyre (https://github.com/caitlynfyre/GyroVI), modified by mathpmelo in December 2026. The entries marked as a modified version, and 0.5.0, are the modifications.

## 0.5.0 (modified version, not by the original author)

- New PAD page: the settings of `dualsense-speaker` and `dualsense-gps`, changed in the game.
- One version number for all the mods of this repository.

## 0.4.2-phone.7 (modified version, not by the original author)

- The touchpad starts the gyro with a finger resting on it, no longer with a press (Gyro While Driving). On a DualSense or DualShock 4; other controllers still press.
- New on the SPEED page, Gyro While Aiming, for on foot and for passengers: every aim (as before), only while touching the touchpad, only while not touching it, or in focus mode only.

## 0.4.2-phone.6 (modified version, not by the original author)

- At the wheel the gyro no longer swings the camera for as long as a weapon is out: it runs in focus mode only. Gyro While Driving (SPEED page) changes that to holding the touchpad or Share, whenever armed (as before), or off. Passengers aim as before.

## 0.4.2-phone.5 (modified version, not by the original author)

- Gyro in the phone's camera, without LT. New PHONE page: Phone Camera Speed (0 turns it off there).
- Both of the phone's cameras, front and back, are recognised from the phone's own state.
- A button that freezes the gyro for the picture: L2 / LT held by default, or L3, R3, the touchpad or Share; hold, or press on and off.

## 0.4.2

- Aiming after a lock is no longer slow. The game zooms in when it locks on, and the gyro slowed down with that zoom. Now it keeps its full speed once you broke free. Long scopes still slow down.
- New on the LOCK-ON page: Slow Down After Lock-On (On brings the old behaviour back), Speed After Lock-On, and Up / Down After Lock-On to reach the legs or the head faster.

## 0.4.1

- Fixed: choosing food in a cupboard or fridge could open the Gyro Aim menu. VISE still counted the pause menu entry as selected.
- Fixed: on the pause menu page, moving down (or any other direction) closed the page.
- The log now says how the menu was opened, and which GyroVI version runs.

## 0.4.0

- New controllers: DualSense, DualSense Edge, DualShock 4, and Switch Pro, Joy-Con and others through SDL. Not tried on real ones yet: please report.
- Quick Setup: three short steps teach the mod your controller and the motion you like.
- The controller you use is the one that aims. Drift is learned for each one.
- The touchpad can be used for Hold To Reposition.

## 0.3.1

- Fixed: after using the menu, the game could lose its buttons (jump, attack, weapon wheel, pause menu).
- Fixed: button pictures flickering between keyboard and controller after the controller reconnected.
- The game's pause menu now closes the F3 menu.

## 0.3.0

- Smooth camera at uneven frame rates, calmer hand shake.
- Roll and turn, together or one of them.
- New menu. The controller works in it.

## 0.2.1

- First version that aims in the game: lock-on with break free, scopes, GameSir G7 Pro.
