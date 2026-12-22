//! A press of the touchpad on the map is the cross button: it picks what is under the map's cursor. Done in the reports the launcher reads.
use pad_common::{imports, log, map};
use std::cell::Cell;
use std::sync::atomic::{AtomicBool, AtomicU8, AtomicUsize, Ordering::*};
use windows::Win32::Foundation::HANDLE;

static READ: AtomicUsize = AtomicUsize::new(0);
static RESULT: AtomicUsize = AtomicUsize::new(0);
static RESULT_EX: AtomicUsize = AtomicUsize::new(0);
static PRESS: AtomicU8 = AtomicU8::new(0);
static SAID: AtomicBool = AtomicBool::new(false);
thread_local!(static WAITING: Cell<(usize, usize)> = const { Cell::new((0, 0)) });

pub fn install() {
    let all = [("GetOverlappedResultEx", result_ex as *const () as usize, &RESULT_EX), ("GetOverlappedResult", result as *const () as usize, &RESULT), ("ReadFile", read as *const () as usize, &READ)];
    for (name, to, original) in all {
        if let Err(e) = imports::hook(name, to, original) { log(&format!("a press on the map: {e}")); }
    }
}

/// A press that began on the map stays the cross until it ends, and one that began elsewhere stays what it was.
fn press(report: &mut [u8], on_map: bool, state: &AtomicU8) -> bool {
    if report[0] != 1 { return false; }
    if report[10] & 2 == 0 { state.store(0, Relaxed); return false; }
    if state.load(Relaxed) == 0 { state.store(if on_map { 1 } else { 2 }, Relaxed); }
    if state.load(Relaxed) != 1 { return false; }
    report[10] &= !2;
    report[8] |= 0x20;
    true
}

unsafe fn arrived(data: usize) {
    // SAFETY: the launcher's buffer of 64 bytes, filled by the read that just ended, on its thread.
    let report = unsafe { std::slice::from_raw_parts_mut(data as *mut u8, 64) };
    let began = PRESS.load(Relaxed) == 0;
    let on_map = map::open();
    if press(report, on_map, &PRESS) && began { log(&format!("a press on the map is the cross button ({})", map::snapshot())); }
    else if began && PRESS.load(Relaxed) == 2 && !SAID.swap(true, Relaxed) { log("a press off the map goes to the game as it is"); }
}

extern "system" fn read(file: HANDLE, data: usize, n: u32, got: usize, overlapped: usize) -> i32 {
    // SAFETY: the function as it was, with its arguments.
    let done = unsafe { std::mem::transmute::<usize, extern "system" fn(HANDLE, usize, u32, usize, usize) -> i32>(READ.load(Acquire)) }(file, data, n, got, overlapped);
    if n == 64 && data != 0 && overlapped != 0 {
        // SAFETY: plain reads; the caller looks at the last error next.
        let error = unsafe { windows::Win32::Foundation::GetLastError() };
        if imports::dualsense(file) { WAITING.set((overlapped, data)); }
        unsafe { windows::Win32::Foundation::SetLastError(error) };
    }
    done
}

fn ended(overlapped: usize, done: i32) {
    let (waiting, data) = WAITING.get();
    if done != 0 && waiting != 0 && waiting == overlapped {
        WAITING.set((0, 0));
        // SAFETY: that read's buffer, still the launcher's.
        unsafe { arrived(data) };
    }
}

extern "system" fn result(file: HANDLE, overlapped: usize, got: usize, wait: i32) -> i32 {
    // SAFETY: as above.
    let done = unsafe { std::mem::transmute::<usize, extern "system" fn(HANDLE, usize, usize, i32) -> i32>(RESULT.load(Acquire)) }(file, overlapped, got, wait);
    ended(overlapped, done);
    done
}

extern "system" fn result_ex(file: HANDLE, overlapped: usize, got: usize, ms: u32, alertable: i32) -> i32 {
    // SAFETY: as above.
    let done = unsafe { std::mem::transmute::<usize, extern "system" fn(HANDLE, usize, usize, u32, i32) -> i32>(RESULT_EX.load(Acquire)) }(file, overlapped, got, ms, alertable);
    ended(overlapped, done);
    done
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_a_press_that_began_on_the_map() {
        let s = AtomicU8::new(0);
        let held = || { let mut r = [0u8; 64]; (r[0], r[8], r[10]) = (1, 8, 2); r };
        let mut r = held();
        assert!(press(&mut r, true, &s) && r[8] == 0x28 && r[10] == 0);
        assert!(press(&mut held(), false, &s), "until it ends");
        let mut up = [0u8; 64];
        up[0] = 1;
        assert!(!press(&mut up, true, &s));
        let mut r = held();
        assert!(!press(&mut r, false, &s) && r[10] == 2);
        assert!(!press(&mut held(), true, &s), "held while the map opens");
    }
}
