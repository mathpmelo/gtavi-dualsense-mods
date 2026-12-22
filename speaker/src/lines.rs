//! The lines of speech of the last call. The game gives them all while the phone still rings, each with a sound that is over in state 6.
use pad_common::now_ms;
use std::ffi::c_void;
use std::sync::Mutex;
use std::sync::atomic::{AtomicU32, Ordering::Relaxed};
use windows::Win32::System::{Diagnostics::Debug::ReadProcessMemory, Threading::GetCurrentProcess};

/// In a line: its sound. In a sound: its owner and its state.
const SOUND: usize = 24;
const OWNER: usize = 456;
const STATE: usize = 532;
const OVER: u32 = 6;
/// Lines given this close together are one call's.
const ONE_CALL: u64 = 2000;

struct Given { at: u64, sounds: Vec<(usize, usize)> }
static LAST: Mutex<Given> = Mutex::new(Given { at: 0, sounds: Vec::new() });
static NEW: AtomicU32 = AtomicU32::new(0);

/// A sound may be gone, so it is read through the system: an address that is not there is no crash.
fn read<T: Copy + Default>(at: usize) -> Option<T> {
    let mut v = T::default();
    // SAFETY: a checked copy into a plain number of ours.
    unsafe { ReadProcessMemory(GetCurrentProcess(), at as *const c_void, (&raw mut v).cast(), size_of::<T>(), None) }.ok()?;
    Some(v)
}

/// Its place is used again by other sounds, with other owners.
fn over((sound, owner): (usize, usize)) -> bool {
    read::<usize>(sound + OWNER) != Some(owner) || read::<u32>(sound + STATE).is_none_or(|s| s == OVER)
}

/// The game has just been given `line` on the phone's route.
pub fn given(line: usize) {
    NEW.fetch_add(1, Relaxed);
    let Some(sound) = read::<usize>(line + SOUND).filter(|&s| s != 0) else { return };
    let Some(owner) = read::<usize>(sound + OWNER).filter(|&o| o != 0) else { return };
    let mut l = LAST.lock().unwrap_or_else(|e| e.into_inner());
    let now = now_ms();
    if now.saturating_sub(l.at) > ONE_CALL {
        l.sounds.retain(|&s| !over(s));
    }
    l.at = now;
    if l.sounds.len() < 64 {
        l.sounds.push((sound, owner));
    }
}

pub fn unsaid() -> bool {
    let mut l = LAST.lock().unwrap_or_else(|e| e.into_inner());
    l.sounds.retain(|&s| !over(s));
    !l.sounds.is_empty()
}

/// For the log, while lines are given or left.
pub fn news() -> Option<String> {
    let new = NEW.swap(0, Relaxed);
    unsaid();
    let left = LAST.lock().unwrap_or_else(|e| e.into_inner()).sounds.len();
    (new > 0 || left > 0).then(|| format!("a call's lines: {new} new, {left} not said yet"))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn until_the_last_line_is_said() {
        let mut sounds = [[0u64; 80]; 2];
        for (i, s) in sounds.iter_mut().enumerate() {
            s[OWNER / 8] = 0x1_0000 + i as u64;
            let line = [0, 0, 0, s.as_ptr() as usize];
            given(line.as_ptr() as usize);
        }
        assert!(unsaid());
        // SAFETY: ours; written as the game would, behind the compiler's back.
        unsafe {
            let at = sounds.as_mut_ptr() as usize;
            ((at + STATE) as *mut u32).write_volatile(OVER);
            assert!(unsaid());
            ((at + 640 + OWNER) as *mut usize).write_volatile(5);
        }
        assert!(!unsaid());
        given(8);
        assert!(!unsaid(), "no such line");
    }
}
