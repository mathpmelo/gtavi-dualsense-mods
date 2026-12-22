# DualSense mods for GTA VI

Four mods for playing with a DualSense on PC. Each one is a single file that works on its own, so take only the ones you want.

| File | What it does | Connection |
| --- | --- | --- |
| `dualsense-speaker.dll` | The phone, calls and the police radio play on the controller's speaker | USB cable |
| `dualsense-map.dll` | The touchpad moves the map: one finger drags, two zoom, a press picks what is under the cursor | USB cable or Bluetooth |
| `dualsense-gps.asi` | You feel the next GPS turn in your hands: taps on the side of the turn, faster as it gets closer | USB cable |
| `gyro-aim.asi` | Aim by moving the controller. A modified [GyroVI](https://github.com/caitlynfyre/GyroVI), see [below](#gyro-aim-is-a-modified-gyrovi) | USB cable or Bluetooth |

They are made for **GTA VI 1.0.2.1** and do nothing on another version. They were played with on LARP more better 0.8.1 and VODKA 0.9.0-rc.4, by USB cable.

## Install

Close the game and download the files from [Releases](https://github.com/mathpmelo/gtavi-dualsense-mods/releases/latest).

- `dualsense-speaker.dll` and `dualsense-map.dll` go into your port's `mods` folder. Create it if it is not there.
- `dualsense-gps.asi` and `gyro-aim.asi` go into the `plugins` folder of [VISE](https://github.com/letilav0/vise), the one beside `vise_core.dll`. They need VISE 0.5.0 or newer.

For the gyro, start the game, press **F3**, go to **SETUP** and choose **Quick Setup**.

To update, replace the file; your settings are kept. To remove a mod, delete its file. With [YAGL](https://github.com/joaovperin/gta-saveswitcher) you can add them by this page's address, and it tells you when there is a new version.

If your port already plays the phone on the controller or moves the map by the touchpad, turn that off in the port or leave that mod out. Use either this `gyro-aim.asi` or the original one, not both.

## Settings

With `gyro-aim` installed, **F3 > PAD** changes the speaker and the GPS in the game. Each mod also has an `.ini` file beside itself, made the first time the game runs.

**`dualsense-speaker.ini`** (changes work at once)

| Setting | Values | |
| --- | --- | --- |
| `volume` | 0 to 100 | Everything on the speaker |
| `phone_volume`, `police_volume` | 0 to 200 | 100 is the normal mix |
| `phone`, `police` | on / off | |
| `on_map` | on / off | off: silent while the map is open |
| `test` | a number | A new number plays a test sound |

**`dualsense-map.ini`** (changes work at once)

| Setting | Values | |
| --- | --- | --- |
| `drag`, `zoom` | 10 to 500 | Speed, in percent |
| `grab` | on / off | off: the view goes with the finger; on: the finger holds the map |

**`dualsense-gps.ini`** (read when the game starts)

| Setting | Values | |
| --- | --- | --- |
| `strength` | 0 to 100 | |
| `early_seconds` | 2 to 10 | How long before the turn it begins |
| `style` | 0 to 9 | 0 off, 1 arrow, 2 knock, 3 sweep, 4 rhythm, 5 fine taps (default), 6 trigger, 7 fine walk, 8 fine sweep, 9 deep sweep |

## gyro-aim is a modified GyroVI

[GyroVI](https://github.com/caitlynfyre/GyroVI) is by caitlynfyre. This is its version 0.4.2, modified by mathpmelo in December 2026. Please don't report problems of this one to the original author. What is different:

- Gyro in the phone's camera, without LT, and a button that freezes it for the picture
- At the wheel the gyro waits for focus mode instead of running whenever a weapon is out; can be changed
- The touchpad can start or stop the gyro with a finger resting on it
- The PAD page for the speaker and the GPS

The details are in its [CHANGELOG](gyro-aim/CHANGELOG.md).

## Something is wrong?

The speaker and the map write a `.log` file beside themselves; the other two write to `vise.log`. Please [open an issue](https://github.com/mathpmelo/gtavi-dualsense-mods/issues) with that file, your port and its version.

## Build

You need Rust, CMake and Visual Studio with C++ on Windows. This tests and builds everything into `release`:

```powershell
.\build.ps1
```

The version of all four is the one in `Cargo.toml`.

## Credits

- [GyroVI](https://github.com/caitlynfyre/GyroVI) by caitlynfyre (GPL-3.0), in `gyro-aim`.
- The speaker and the map are ported from LARP and VODKA (GPL-3.0-or-later). The speaker also builds on [dualsense-ps5-parity](https://github.com/Chris346logo/dualsense-ps5-parity) by Chris346logo (GPL-3.0).
- [VISE](https://github.com/letilav0/vise) by letilav0 (MIT), [GamepadMotionHelpers](https://github.com/JibbSmart/GamepadMotionHelpers) by Julian "Jibb" Smart (MIT) and [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu (BSD-2-Clause), in `third_party`.

## License

[GPL-3.0](LICENSE). Not affiliated with Rockstar Games, Take-Two or Sony.
