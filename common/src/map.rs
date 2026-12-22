//! The game's map: its handler's update, taken at its place in the class's table, so that a launcher's own hook in the function stays.
use crate::patch;
use std::sync::atomic::{AtomicU32, AtomicU64, AtomicUsize, Ordering::*};

const TABLE: usize = 0x061b_ae50;
const UPDATE_PLACE: usize = 0x061b_ae88;
const UPDATE: usize = 0x0232_2ea0;

static BASE: AtomicUsize = AtomicUsize::new(0);
static ORIGINAL: AtomicUsize = AtomicUsize::new(0);
static BEFORE: AtomicUsize = AtomicUsize::new(0);
static LAST: AtomicU64 = AtomicU64::new(0);
static SEEN: [AtomicU32; 32] = [const { AtomicU32::new(0) }; 32];
static WHO: AtomicU64 = AtomicU64::new(0);

/// What the last update saw, to tell the big map from a small one in another screen: the handler, its camera's flags and its viewport.
pub fn snapshot() -> String {
    let v: Vec<String> = SEEN.iter().map(|x| format!("{:08x}", x.load(Relaxed))).collect();
    format!("handler {:#x} | handler+0x38.. {} | cam+0x140.. {} | view {}", WHO.load(Relaxed), v[..8].join(" "), v[8..16].join(" "), v[16..].join(" "))
}

/// # Safety
/// Checked pointers of the live handler and camera, on the game's thread.
unsafe fn remember(h: u64, cam: u64) {
    // SAFETY: the caller's.
    unsafe {
        WHO.store(h, Relaxed);
        for i in 0..8 { SEEN[i].store(*((h + 0x38 + 4 * i as u64) as *const u32), Relaxed); }
        for i in 0..8 { SEEN[8 + i].store(*((cam + 0x140 + 4 * i as u64) as *const u32), Relaxed); }
        let view = *((cam + 0x1c0) as *const u64);
        for i in 0..16 { SEEN[16 + i].store(*((view + 4 * i as u64) as *const u32), Relaxed); }
    }
}

pub fn ok(at: u64) -> bool { at >= 0x1_0000 && at >> 47 == 0 && at & 3 == 0 }

extern "system" fn update(handler: usize) -> usize {
    let base = BASE.load(Relaxed);
    // SAFETY: the game's handler in its own update; each pointer is checked before it is read.
    unsafe {
        let h = handler as u64;
        let bound = ok(h) && *(h as *const u64) == (base + TABLE) as u64 && *((h + 0x3c) as *const u8) != 0 && ok(*((h + 0x48) as *const u64));
        if bound && let Some(cam) = camera(h) {
            LAST.store(crate::now_ms(), Relaxed);
            remember(h, cam);
            let before = BEFORE.load(Relaxed);
            if before != 0 { std::mem::transmute::<usize, unsafe fn(usize, u64, u64)>(before)(base, h, cam); }
        }
        std::mem::transmute::<usize, extern "system" fn(usize) -> usize>(ORIGINAL.load(Acquire))(handler)
    }
}

/// The map's camera, while it is a visible widget with a viewport.
unsafe fn camera(handler: u64) -> Option<u64> {
    // SAFETY: the caller's; checked pointers.
    unsafe {
        let holder = *((handler + 0x30) as *const u64);
        if !ok(holder) { return None; }
        let c = *((holder + 0x10) as *const u64);
        let seen = ok(c) && c & 15 == 0 && ok(*(c as *const u64)) && *((c + 0x148) as *const u32) & 0x400 == 0 && *((c + 0x153) as *const u8) == 1 && *((c + 0x155) as *const u8) == 1;
        (seen && ok(*((c + 0x1c0) as *const u64))).then_some(c)
    }
}

/// `before` runs on the game's thread in front of each update of the open map.
/// # Safety
/// The image is at `base`.
pub unsafe fn install(base: usize, before: Option<unsafe fn(usize, u64, u64)>) -> Result<(), String> {
    BASE.store(base, Release);
    BEFORE.store(before.map_or(0, |f| f as usize), Release);
    let place = base + UPDATE_PLACE;
    // SAFETY: inside the image.
    let now = unsafe { *(place as *const usize) };
    // The other of these mods may be there already; anything below the image is not relocated yet.
    if now != base + UPDATE && !crate::title::ours(now) { return Err(format!("another function in the map's table ({now:#x})")); }
    ORIGINAL.store(now, Release);
    // SAFETY: an aligned pointer, replaced whole.
    unsafe { patch::write(place, &(update as *const () as usize).to_le_bytes()) }
}

/// The map is open.
pub fn open() -> bool {
    let last = LAST.load(Relaxed);
    last != 0 && crate::now_ms().saturating_sub(last) <= 250
}
