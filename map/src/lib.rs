//! GTA VI's map by the DualSense's touchpad: one finger moves it, two zoom it. For 1.0.2.1, in any launcher that loads DLLs.
//! The game's own camera functions do it, called in front of the map's update. Ported from LARP/VODKA's mouselook.rs (GPL-3.0-or-later).
mod click;
mod touch;

use pad_common::map::{self, ok};
use pad_common::{hid::Pad, log, mod_entry, patch, settings::Settings, title};
use std::sync::Mutex;
use std::time::{Duration, Instant};
use touch::{Motion, Touch};

mod_entry!("dualsense-map", start);

const MAP_MANAGER: usize = 0x074f_c260;
/// The game's functions used here, and how each starts.
const ADD: (usize, &[u8]) = (0x022d_aac0, &[0x56, 0x48, 0x83, 0xec, 0x60]);
const ZOOM: (usize, &[u8]) = (0x022d_af20, &[0x48, 0x83, 0xec, 0x28, 0x48, 0x83, 0xb9, 0xc0, 0x01, 0, 0, 0]);
const TO_WORLD: (usize, &[u8]) = (0x022d_a8c0, &[0x56, 0x48, 0x83, 0xec, 0x30, 0x48, 0x89, 0xce]);
const SET_INTERIOR: (usize, &[u8]) = (0x022d_a980, &[0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48]);
const DRAGGED: (usize, &[u8]) = (0x022c_9be0, &[0x56, 0x48, 0x83, 0xec, 0x40, 0xc4, 0xe2, 0x79]);
const INIT_CURSOR: (usize, &[u8]) = (0x0232_4060, &[0x56, 0x57, 0x48, 0x83, 0xec, 0x48, 0x48, 0x89]);
const CURSOR_ON: (usize, &[u8]) = (0x0232_40c0, &[0x48, 0x81, 0xc1, 0x59, 0x01, 0, 0, 0x45]);
const PANNED: (usize, &[u8]) = (0x0232_4120, &[0x38, 0x91, 0x5b, 0x01, 0, 0, 0x75, 0x01]);
const NOT_IDLE: (usize, &[u8]) = (0x022d_dfc0, &[0xc7, 0x81, 0xb8, 0x04, 0, 0, 0, 0]);
const USED: [(usize, &[u8]); 9] = [ADD, ZOOM, TO_WORLD, SET_INTERIOR, DRAGGED, INIT_CURSOR, CURSOR_ON, PANNED, NOT_IDLE];

const DEFAULTS: &str = "\
# DualSense touchpad on the map. Saved changes work at once, without closing the game.
# 10 to 500 (percent)
drag = 150
zoom = 100
# off: the view goes with the finger; on: the finger holds the map
grab = off
";

/// What the fingers did since the map's last update.
static WAITING: Mutex<Motion> = Mutex::new(Motion { pan: [0.0; 2], zoom: 0.0 });

fn waiting() -> std::sync::MutexGuard<'static, Motion> {
    WAITING.lock().unwrap_or_else(|e| e.into_inner())
}

/// Clancy moves its map by the touchpad itself, and so does a VODKA with the `ds_touch_grab` row in its F10 menu.
fn launcher_has_it() -> bool {
    let exe = std::env::current_exe().ok();
    let row = |b: Vec<u8>| b.windows(13).any(|w| w == b"ds_touch_grab");
    if exe.as_ref().and_then(|e| std::fs::read(e).ok()).is_some_and(row) {
        return !std::env::var("LARP_DS_TOUCHPAD").is_ok_and(|v| matches!(v.trim(), "0" | "off"));
    }
    let clancy = exe.is_some_and(|e| e.file_stem().is_some_and(|n| n.eq_ignore_ascii_case("clancy")));
    clancy && !std::env::var("CLANCY_DS_TOUCHPAD").is_ok_and(|v| matches!(v.trim(), "0" | "off"))
}

fn start() {
    let mut settings = Settings::default();
    settings.refresh(DEFAULTS);
    if launcher_has_it() {
        return log("not started: this launcher already has the map on the touchpad");
    }
    // SAFETY: the mapped image; the hook goes in only with every function as expected.
    let placed = title::wait(|base| unsafe { USED.iter().all(|(at, bytes)| patch::is(base + at, bytes)) && map::install(base, Some(move_map)).is_ok() });
    if placed.is_none() {
        return log("not started: GTA VI 1.0.2.1 is not in this process, or something else changed its map");
    }
    log("in place");
    click::install();
    if std::env::var_os("DUALSENSE_MAP_TEST").is_some() {
        std::thread::spawn(act);
    }
    read(settings);
}

/// `DUALSENSE_MAP_TEST`: with no hand on the pad, the open map is moved to a side and back, then zoomed in and out.
fn act() {
    let mut step = 0;
    loop {
        std::thread::sleep(Duration::from_millis(100));
        if !map::open() {
            continue;
        }
        step += 1;
        let mut w = waiting();
        match step {
            20..50 => w.pan[0] += 0.03,
            90..110 => w.zoom -= 40.0,
            150..170 => w.zoom += 60.0,
            _ => {}
        }
    }
}

/// The touchpad, for as long as the game runs.
fn read(mut settings: Settings) {
    let mut report = [0u8; 78];
    let mut checked = Instant::now();
    let mut said = false;
    loop {
        let Some(pad) = Pad::open() else {
            if !said {
                said = true;
                log("no DualSense; looking for it");
            }
            std::thread::sleep(Duration::from_secs(2));
            continue;
        };
        said = false;
        log(if pad.bluetooth { "DualSense by Bluetooth" } else { "DualSense by cable" });
        let mut touch = Touch::new();
        let mut moving = false;
        while let Some(n) = pad.read(&mut report) {
            if checked.elapsed() >= Duration::from_secs(1) {
                checked = Instant::now();
                settings.refresh(DEFAULTS);
            }
            let Some(fingers) = touch::fingers(&report[..n]) else { continue };
            let click = report[if report[0] == 0x31 { 11 } else { 10 }] & 2 != 0;
            let m = touch.update(fingers, click, map::open());
            if m == Motion::default() {
                continue;
            }
            if !moving {
                moving = true;
                log("the map moves by the touchpad");
            }
            let k = settings.number("drag", 150.0, 10.0..=500.0) / 100.0 * if settings.on("grab", false) { 1.0 } else { -1.0 };
            let mut w = waiting();
            w.pan = [w.pan[0] + m.pan[0] * k, w.pan[1] + m.pan[1] * k];
            w.zoom += m.zoom * settings.number("zoom", 100.0, 10.0..=500.0) / 100.0;
        }
        log("the DualSense went away");
        std::thread::sleep(Duration::from_secs(1));
    }
}

#[repr(C, align(16))]
struct Vec4([f32; 4]);

/// On the game's thread, before the open map's update.
unsafe fn move_map(base: usize, handler: u64, cam: u64) {
    // SAFETY: the live handler and camera; every function called was compared before the hook went in.
    unsafe {
        // Still opening: what waits, waits.
        if *((cam + 0x450) as *const u32) != 0 {
            return;
        }
        let m = std::mem::take(&mut *waiting());
        if m == Motion::default() {
            return;
        }
        let cursor_on: extern "system" fn(u64, u8) = std::mem::transmute(base + CURSOR_ON.0);
        if *((handler + 0x159) as *const u8) == 0 {
            let init: extern "system" fn(u64) = std::mem::transmute(base + INIT_CURSOR.0);
            init(handler);
            cursor_on(handler, 1);
        }
        // A glide the game had started ends.
        if *((cam + 0x350) as *const u32) != 0 {
            *((cam + 0x350) as *mut u32) = 0;
            *((cam + 0x478) as *mut u32) = 0;
        }
        let mut moved = false;
        if m.pan != [0.0; 2]
            && let Some(d) = world(base, cam, m.pan)
        {
            let add: extern "system" fn(u64, *const Vec4) -> u8 = std::mem::transmute(base + ADD.0);
            add(cam, &Vec4([d[0], d[1], 0.0, 0.0]));
            moved = true;
        }
        let manager = *((base + MAP_MANAGER) as *const u64);
        if m.zoom != 0.0 {
            if *((cam + 0x3cc) as *const u8) == 0 {
                let zoom: extern "system" fn(u64, f32, *const Vec4) -> u8 = std::mem::transmute(base + ZOOM.0);
                zoom(cam, 1.24f32.powf((m.zoom / 120.0).clamp(-12.0, 12.0)), &Vec4([0.5, 0.5, 0.0, 0.0]));
                moved = true;
            } else if m.zoom < 0.0 && !(ok(manager) && *((manager + 0x486) as *const u8) != 0) {
                // Out of a building's map, unless the game keeps it there.
                let interior: extern "system" fn(u64, u8, u8) = std::mem::transmute(base + SET_INTERIOR.0);
                interior(cam, 0, 1);
                cursor_on(handler, 1);
                moved = true;
            }
        }
        if moved {
            if std::env::var_os("DUALSENSE_MAP_TEST").is_some() {
                log(&format!("moved: pan {:?} zoom {} scale {}", m.pan, m.zoom, *((cam + 0x314) as *const f32)));
            }
            *((cam + 0x48b) as *mut u8) = 2;
            let dragged: extern "system" fn(u64) = std::mem::transmute(base + DRAGGED.0);
            dragged(cam);
            if ok(manager) {
                let not_idle: extern "system" fn(u64) = std::mem::transmute(base + NOT_IDLE.0);
                not_idle(manager);
            }
            let panned: extern "system" fn(u64, u8) = std::mem::transmute(base + PANNED.0);
            panned(handler, 1);
        }
    }
}

/// A drag over the picture as the world's motion under it: both ends cast onto the map's plane.
unsafe fn world(base: usize, cam: u64, pan: [f32; 2]) -> Option<[f32; 2]> {
    // SAFETY: the caller's.
    unsafe {
        let viewport = *((cam + 0x1c0) as *const u64);
        let plane = *((cam + 0x308) as *const f32);
        if !ok(viewport) || !plane.is_finite() {
            return None;
        }
        let (x, y) = (pan[0].clamp(-0.8, 0.8) / 2.0, pan[1].clamp(-0.7, 0.7) / 2.0);
        let cast: extern "system" fn(u64, *const Vec4, f32, *mut Vec4) -> u8 = std::mem::transmute(base + TO_WORLD.0);
        let (mut a, mut b) = (Vec4([f32::NAN; 4]), Vec4([f32::NAN; 4]));
        if cast(viewport, &Vec4([0.5 - x, 0.5 - y, 0.0, 0.0]), plane, &mut a) == 0 || cast(viewport, &Vec4([0.5 + x, 0.5 + y, 0.0, 0.0]), plane, &mut b) == 0 {
            return None;
        }
        let d = [a.0[0] - b.0[0], a.0[1] - b.0[1]];
        (d[0].is_finite() && d[1].is_finite() && d[0].hypot(d[1]) <= 8000.0).then_some(d)
    }
}
