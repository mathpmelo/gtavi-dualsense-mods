//! The phone, calls and the police radio on the DualSense's speaker, as on the PS5, for GTA VI 1.0.2.1 in any launcher that loads DLLs.
//!
//! The PS5 build makes a mono mix group, `Pad`, before `PadHaptics`. The Xbox build does not; it is made here in the same place. Each
//! voice's routing then also sends the pad's voices there, and the group's samples are taken at the mixer's output step and played on the
//! pad. Every place changed is a call in the game that the launchers leave alone, so their own haptics stay as they are.
//! Ported from LARP/VODKA's speaker.rs and Chris346logo/dualsense-ps5-parity (GPL-3.0-or-later).
mod call;
mod lines;
mod player;
mod rumble;

use pad_common::{log, map, mod_entry, now_ms, patch, settings::Settings, title};
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicU32, AtomicU64, AtomicUsize, Ordering::*};

mod_entry!("dualsense-speaker", start);

const MAKERS_CALL: usize = 0x1d2_dd9d;
const PAD_HAPTICS_MAKER: usize = 0x5cb_2fd0;
const MAKE_GROUP: usize = 0x180_e380;
const REGISTER_GROUP: usize = 0x58f_baa0;
const ROUTE_CALL: usize = 0x4de_67fd;
const ROUTE: usize = 0x4de_6a20;
const SEND: usize = 0x4de_7800;
const SEND_ENTRY: [u8; 8] = [0x48, 0x83, 0xec, 0x48, 0x83, 0xf9, 0xff, 0x74];
/// The only call of the mixer's output step.
const OUTPUT_CALL: usize = 0x4e5_9702;
const OUTPUT_STEP: usize = 0x4e5_9960;
/// The routing's branch to its selector-6 case: with other bytes, the launcher already plays the phone's own sounds on the pad.
const SELECTOR_6: usize = 0x4de_6bc0;
const SELECTOR_6_BYTES: [u8; 6] = [0x0f, 0x84, 0xf6, 0x03, 0x00, 0x00];
const LINE_PLAY: usize = 0x1aa_9bb0;
const LINE_PLAY_ENTRY: [u8; 6] = [0x41, 0x57, 0x41, 0x56, 0x41, 0x55];
/// The game's mix manager, and in it: the room for groups, how many are made, the groups, how many are registered (of 18).
const MANAGER: usize = 0xa92_4088;
const ROOM: usize = 0x10;
const MADE: usize = 0x14;
const GROUPS: usize = 0x18;
const REGISTERED: usize = 0x12d0;
const GROUP_SIZE: usize = 0x820;
/// In a group: its channels' buffers and how many.
const BUFFERS: usize = 0x670;
const CHANNELS: usize = 0x7d0;

const DEFAULTS: &str = "\
# DualSense speaker. Saved changes are heard at once, without closing the game.
# 0 to 100
volume = 30
# 0 to 200; 100 is the normal mix (the radio is quiet in the game, so its normal is already raised)
phone_volume = 100
police_volume = 100
# on / off
phone = on
police = on
# off: silent while the map is open (its sounds buzz in the hand)
on_map = off
# a new number plays a test sound on the pad
test = 0
";

static BASE: AtomicUsize = AtomicUsize::new(0);
static GROUP: AtomicUsize = AtomicUsize::new(0);
static GROUP_ID: AtomicI32 = AtomicI32::new(-1);
/// The launcher's own group for the pad's speaker, once the phone has rung on it: what is heard there, is heard for sure.
static LAUNCHERS: AtomicI32 = AtomicI32::new(-1);
static LINE_WAS: AtomicUsize = AtomicUsize::new(0);
static CALLS: call::Calls = call::Calls::new();
/// `DUALSENSE_SPEAKER_TEST`: what people in the street say goes to the pad too, as a call's would.
static TEST: AtomicBool = AtomicBool::new(false);
static LAUNCHER_HAS_PHONE: AtomicBool = AtomicBool::new(false);
static PHONE: AtomicBool = AtomicBool::new(true);
static POLICE: AtomicBool = AtomicBool::new(true);
static ON_MAP: AtomicBool = AtomicBool::new(false);
static VOLUME: AtomicU32 = AtomicU32::new(0);
/// Each kind's share of the volume: the phone's own sounds and a call's, the radio's.
const PHONE_NORMAL: f32 = 1.5;
const POLICE_NORMAL: f32 = 3.0;
static PHONE_GAIN: AtomicU32 = AtomicU32::new(0);
static POLICE_GAIN: AtomicU32 = AtomicU32::new(0);
/// Voices sent to the pad, for the log: the phone's own sounds, a call's, the radio's.
static SENT: [AtomicU32; 3] = [const { AtomicU32::new(0) }; 3];
/// Every voice the routing sees, by selector, and the loudest gain of each: logged while the phone rings or talks.
static SEEN: [AtomicU32; 256] = [const { AtomicU32::new(0) }; 256];
static SEEN_GAIN: [AtomicU32; 256] = [const { AtomicU32::new(0) }; 256];
static WATCH_UNTIL: AtomicU64 = AtomicU64::new(0);

fn watch(ms: u64) {
    WATCH_UNTIL.fetch_max(now_ms() + ms, Relaxed);
}

/// While the phone is in use: which selectors played, how often and how loud, since the last time.
pub fn seen() -> Option<String> {
    let counts: Vec<(usize, u32, f32)> = (0..256)
        .map(|i| (i, SEEN[i].swap(0, Relaxed), f32::from_bits(SEEN_GAIN[i].swap(0, Relaxed))))
        .filter(|&(_, n, _)| n > 0)
        .collect();
    if now_ms() > WATCH_UNTIL.load(Relaxed) || counts.is_empty() {
        return None;
    }
    let mut counts = counts;
    counts.sort_by(|a, b| b.1.cmp(&a.1));
    let list: Vec<String> = counts.iter().take(16).map(|(s, n, g)| format!("{s:#x}:{n}@{g:.2}")).collect();
    Some(format!("selectors heard: {}", list.join(" ")))
}

fn apply(s: &mut Settings, test: &mut Option<f32>) {
    if !s.refresh(DEFAULTS) {
        return;
    }
    let volume = s.number("volume", 30.0, 0.0..=100.0) / 100.0;
    VOLUME.store(volume.to_bits(), Relaxed);
    // 100 in the file is the normal: 1.5x for the phone, 3x for the radio, which is quiet in the mix.
    let phone = s.number("phone_volume", 100.0, 0.0..=200.0) / 100.0;
    let police = s.number("police_volume", 100.0, 0.0..=200.0) / 100.0;
    PHONE_GAIN.store((phone * PHONE_NORMAL).to_bits(), Relaxed);
    POLICE_GAIN.store((police * POLICE_NORMAL).to_bits(), Relaxed);
    PHONE.store(s.on("phone", true), Relaxed);
    POLICE.store(s.on("police", true), Relaxed);
    ON_MAP.store(s.on("on_map", false), Relaxed);
    let asked = s.number("test", 0.0, f32::MIN..=f32::MAX);
    if test.is_some_and(|was| was != asked) {
        player::beep();
        log("test sound");
    }
    *test = Some(asked);
    log(&format!(
        "settings: volume {:.0}, phone {} at {:.0}%, police {} at {:.0}%",
        volume * 100.0,
        PHONE.load(Relaxed),
        phone * 100.0,
        POLICE.load(Relaxed),
        police * 100.0
    ));
}

fn start() {
    let mut settings = Settings::default();
    let mut test = None;
    apply(&mut settings, &mut test);
    TEST.store(std::env::var_os("DUALSENSE_SPEAKER_TEST").is_some(), Relaxed);
    let whole = |base: usize| {
        [(MAKERS_CALL, PAD_HAPTICS_MAKER), (ROUTE_CALL, ROUTE), (OUTPUT_CALL, OUTPUT_STEP)]
            .into_iter()
            // SAFETY: inside the mapped image.
            .all(|(at, to)| unsafe { patch::called(base + at) } == Some(base + to))
    };
    let Some(base) = title::wait(whole) else {
        return log(match title::find() {
            Some(_) => "not started: this launcher already has the pad's speaker, or changed the same code",
            None => "not started: GTA VI 1.0.2.1 is not in this process",
        });
    };
    // SAFETY: the image, compared above.
    if let Err(e) = unsafe { install(base) } {
        return log(&format!("not started: {e}"));
    }
    std::thread::spawn(player::run);
    rumble::install();
    loop {
        std::thread::sleep(std::time::Duration::from_secs(1));
        apply(&mut settings, &mut test);
    }
}

unsafe fn install(base: usize) -> Result<(), String> {
    // SAFETY: the caller's; each place is compared before it is written.
    unsafe {
        if !patch::is(base + SEND, &SEND_ENTRY) {
            return Err("the game's send is not the expected code".into());
        }
        if *((base + MANAGER) as *const usize) != 0 {
            return Err("loaded too late, the game's sound is already set up: the file goes in the mods folder, not in plugins".into());
        }
        BASE.store(base, Release);
        let call = |at: usize, to: usize, hook: usize| {
            let mut old = [0xe8u8; 5];
            old[1..].copy_from_slice(&((to as i64 - (at + 5) as i64) as i32).to_le_bytes());
            patch::branch(base + at, &old, hook)
        };
        call(MAKERS_CALL, PAD_HAPTICS_MAKER, make_groups as *const () as usize)?;
        call(OUTPUT_CALL, OUTPUT_STEP, output_step as *const () as usize)?;
        call(ROUTE_CALL, ROUTE, route_voice as *const () as usize)?;
        match patch::detour(base + LINE_PLAY, &LINE_PLAY_ENTRY, speech_line as *const () as usize, &LINE_WAS) {
            Ok(_) => CALLS.lines_are_seen(),
            Err(e) => log(&format!("speech lines are not seen ({e}); calls are told by their sounds alone")),
        }
        if let Err(e) = map::install(base, None) {
            log(&format!("the map is not seen: {e}"));
        }
    }
    log(&format!("in place; the game is at {base:#x}"));
    Ok(())
}

/// In place of the call that makes `PadHaptics`: the pad's group first, one channel, as the PS5 makes it.
extern "system" fn make_groups() {
    let base = BASE.load(Acquire);
    // SAFETY: the game's mix manager during its sound's set-up, on its thread.
    unsafe {
        let manager = *((base + MANAGER) as *const usize);
        if manager != 0 {
            let number = |o: usize| *((manager + o) as *const u32);
            if number(MADE) < number(ROOM) && number(REGISTERED) < 18 {
                let make: extern "system" fn(usize, *const u8, u32, u8, u8, i32) -> usize = std::mem::transmute(base + MAKE_GROUP);
                let group = make(manager, c"PadSpeaker".as_ptr().cast(), 1, 1, 0, -1);
                let offset = group.wrapping_sub(*((manager + GROUPS) as *const usize));
                if group != 0 && offset % GROUP_SIZE == 0 && offset / GROUP_SIZE < 4096 {
                    let register: extern "system" fn(usize, usize) = std::mem::transmute(base + REGISTER_GROUP);
                    register(manager, group);
                    GROUP.store(group, Release);
                    GROUP_ID.store((offset / GROUP_SIZE) as i32, Release);
                    log(&format!("the pad's mix group is made (number {})", offset / GROUP_SIZE));
                }
            } else {
                log("no room for the pad's mix group");
            }
        }
        let original: extern "system" fn() = std::mem::transmute(base + PAD_HAPTICS_MAKER);
        original();
        // By now the launcher has placed all it places.
        if !patch::is(base + SELECTOR_6, &SELECTOR_6_BYTES) {
            LAUNCHER_HAS_PHONE.store(true, Relaxed);
            log("the launcher plays the phone's own sounds on the pad; calls and the police are added here");
        }
    }
}

extern "system" fn speech_line(line: usize, params: usize) -> u64 {
    // SAFETY: the line's parameters, which the function reads; then the function as it was.
    unsafe {
        if *((params + 96) as *const u32) == call::PHONE {
            watch(30_000);
        }
        CALLS.line(*((params + 96) as *const u32), now_ms());
        let original: extern "system" fn(usize, usize) -> u64 = std::mem::transmute(LINE_WAS.load(Acquire));
        let result = original(line, params);
        if *((params + 96) as *const u32) == call::PHONE {
            lines::given(line);
        }
        result
    }
}

/// The launcher's speaker group among the groups a sound of the phone's was sent to: made right after ours.
fn launchers(sent_to: &[i32], ours: i32) -> Option<i32> {
    sent_to.iter().copied().find(|&id| ours >= 0 && id > ours && id <= ours + 4)
}

/// In place of the call that fills a voice's sends: as it was, then one more for the pad's voices.
#[allow(clippy::too_many_arguments)]
extern "system" fn route_voice(engine: usize, voice: usize, pan: usize, haptics: usize, params: usize, selector: u32, gain: f32, b: f32, c: f32, sends: usize) {
    type Route = extern "system" fn(usize, usize, usize, usize, usize, u32, f32, f32, f32, usize);
    let base = BASE.load(Relaxed);
    // SAFETY: the routing as it was, with its arguments.
    let original: Route = unsafe { std::mem::transmute(base + ROUTE) };
    // SAFETY: the routing's list of sends: how many at +4, then the groups.
    let count = || unsafe { *((sends + 4) as *const u32) }.min(15) as usize;
    let before = count();
    original(engine, voice, pan, haptics, params, selector, gain, b, c, sends);
    if selector == 6 && LAUNCHER_HAS_PHONE.load(Relaxed) && LAUNCHERS.load(Relaxed) < 0 && count() > before {
        // SAFETY: as above.
        let new = unsafe { std::slice::from_raw_parts((sends + 8 + 4 * before) as *const i32, count() - before) };
        if let Some(id) = launchers(new, GROUP_ID.load(Relaxed)) {
            LAUNCHERS.store(id, Relaxed);
            log(&format!("calls and the police go where the launcher plays the phone (number {id})"));
        }
    }

    if let Some(n) = SEEN.get(selector as usize) {
        n.fetch_add(1, Relaxed);
        SEEN_GAIN[selector as usize].fetch_max(gain.max(0.0).to_bits(), Relaxed);
        if selector == 6 {
            watch(30_000);
        }
    }
    let radio = call::radio(selector, gain);
    // Always told, so that a call is known also with the phone switched on in the middle of it.
    let in_call = !radio && CALLS.heard(selector, now_ms(), lines::unsaid) || TEST.load(Relaxed) && matches!(selector, 0xc | 0xd);
    let kind = if radio {
        if !POLICE.load(Relaxed) {
            return;
        }
        2
    } else if !PHONE.load(Relaxed) {
        return;
    } else if in_call {
        1
    } else if selector == 6 && !LAUNCHER_HAS_PHONE.load(Relaxed) {
        0
    } else {
        return;
    };
    let own = LAUNCHERS.load(Relaxed);
    let id = if own >= 0 { own } else { GROUP_ID.load(Relaxed) };
    // Ours is turned down, and silent on the map, where it is played; the launcher's here.
    let mut level = call::gain(selector, gain);
    level *= f32::from_bits(if kind == 2 { POLICE_GAIN.load(Relaxed) } else { PHONE_GAIN.load(Relaxed) });
    if own >= 0 {
        if map::open() && !ON_MAP.load(Relaxed) {
            return;
        }
        level *= f32::from_bits(VOLUME.load(Relaxed));
    }
    // SAFETY: the routing's list of sends on its caller's stack (15 places), and the game's own send.
    unsafe {
        if id < 0 || own < 0 && !player::playing() || *((sends + 4) as *const u32) >= 15 {
            return;
        }
        let send: extern "system" fn(i32, f32, usize, u32) = std::mem::transmute(base + SEND);
        send(id, level, sends, 0);
    }
    SENT[kind].fetch_add(1, Relaxed);
}

/// In place of the mixer's only call of its output step.
extern "system" fn output_step(group: usize) -> usize {
    // SAFETY: the game's group in its output step, its first channel of 256 samples; then the step, a launcher's hook in it included.
    unsafe {
        if group != 0 && GROUP.load(Relaxed) == group && *((group + CHANNELS) as *const u32) != 0 {
            let channel = *((group + BUFFERS) as *const *const f32);
            if !channel.is_null() {
                player::take(std::slice::from_raw_parts(channel, 256));
            }
        }
        let original: extern "system" fn(usize) -> usize = std::mem::transmute(BASE.load(Relaxed) + OUTPUT_STEP);
        original(group)
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn the_launchers_group() {
        assert_eq!(super::launchers(&[3, 128, 12], 126), Some(128));
        assert_eq!(super::launchers(&[3, 126, 400], 126), None);
        assert_eq!(super::launchers(&[1, 2], -1), None);
    }
}
