//! The launcher's plain rumble, played as tones on the pad's actuator channels. A report that names the rumble motors, even at rest,
//! silences those channels: with them the game's haptics and the GPS mod's. Ported from this project's VODKA branch.
//!
//! Reports are caught in `NtWriteFile`, under every way of writing them: VODKA 0.9 writes through Rust's standard library, which
//! calls it directly, and SDL3 has `WriteFile` of its own; an import hook in the program saw neither.
use pad_common::{imports, log, patch};
use std::sync::atomic::{AtomicU32, AtomicUsize, Ordering::*};
use windows::Win32::Foundation::HANDLE;
use windows::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress};
use windows::core::{s, w};

static WRITE: AtomicUsize = AtomicUsize::new(0);
static SPEEDS: AtomicU32 = AtomicU32::new(0);
/// Reports to the pad whose motors were taken out, for the log.
pub static TAKEN: AtomicU32 = AtomicU32::new(0);

pub fn install() {
    // SAFETY: ntdll's own export, compared before it is written.
    match unsafe { hook() } {
        Ok(()) => log("the rumble of every report to the pad goes with the haptics"),
        Err(e) => log(&format!("rumble stays as it is: {e}")),
    }
}

/// `mov r10, rcx; mov eax, <number>`: a system call's stub, whole instructions without addresses.
fn stub(p: &[u8]) -> bool {
    p.len() >= 8 && p[..4] == [0x4c, 0x8b, 0xd1, 0xb8] && p[6..8] == [0, 0]
}

unsafe fn hook() -> Result<(), String> {
    // SAFETY: the caller's.
    unsafe {
        let ntdll = GetModuleHandleW(w!("ntdll.dll")).map_err(|e| e.to_string())?;
        let at = GetProcAddress(ntdll, s!("NtWriteFile")).ok_or("ntdll has no NtWriteFile")? as usize;
        let start = std::slice::from_raw_parts(at as *const u8, 8).to_vec();
        if !stub(&start) && *(at as *const u8) != 0xe9 {
            return Err(format!("NtWriteFile starts with other code ({start:02x?})"));
        }
        patch::detour(at, &start, nt_write_file as *const () as usize, &WRITE).map(|_| ())
    }
}

/// Takes the motors out of a report by cable; gives their speeds (the heavy one first).
fn take(report: &mut [u8]) -> Option<[u8; 2]> {
    if report[1] & 3 == 0 { return None; }
    report[1] &= !3;
    Some([std::mem::take(&mut report[4]), std::mem::take(&mut report[3])])
}

#[allow(clippy::too_many_arguments)]
extern "system" fn nt_write_file(file: HANDLE, event: usize, apc: usize, context: usize, status: usize, data: *mut u8, n: u32, offset: usize, key: usize) -> i32 {
    // SAFETY: the caller's report, of `n` bytes, in memory of its own (changed in place: an overlapped write still reads it later);
    // then the function as it was.
    unsafe {
        if matches!(n, 48 | 63 | 64) && !data.is_null() && *data == 2 && crate::player::playing() && imports::dualsense(file)
            && let Some([low, high]) = take(std::slice::from_raw_parts_mut(data, n as usize))
        {
            SPEEDS.store(u32::from(low) << 8 | u32::from(high), Relaxed);
            TAKEN.fetch_add(1, Relaxed);
        }
        type Write = extern "system" fn(HANDLE, usize, usize, usize, usize, *mut u8, u32, usize, usize) -> i32;
        let original: Write = std::mem::transmute(WRITE.load(Acquire));
        original(file, event, apc, context, status, data, n, offset, key)
    }
}

pub fn wanted() -> [f32; 2] {
    let s = SPEEDS.load(Relaxed);
    [(s >> 8) as f32 / 255.0, (s & 255) as f32 / 255.0]
}

/// The two motors, the same on both sides: a side is then felt only when it means one.
#[derive(Default)]
pub struct Tones { phase: [f32; 2], level: [f32; 2] }

impl Tones {
    pub fn running(&self, wanted: [f32; 2]) -> bool {
        wanted.iter().chain(&self.level).any(|&v| v > 0.002)
    }
    /// Adds them to channels 3 and 4 of four; speeds change over about 10 ms.
    pub fn add(&mut self, wanted: [f32; 2], out: &mut [f32]) {
        if !self.running(wanted) { return; }
        for o in out.chunks_exact_mut(4) {
            let mut v = 0.0;
            for (m, (hertz, peak)) in [(62.0, 0.45), (170.0, 0.25)].into_iter().enumerate() {
                self.level[m] += (wanted[m] - self.level[m]) * 0.002;
                self.phase[m] = (self.phase[m] + hertz / 48_000.0f32).fract();
                v += peak * self.level[m] * (std::f32::consts::TAU * self.phase[m]).sin();
            }
            o[2] = v;
            o[3] = v;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_motors_leave_the_report_and_the_rest_stays() {
        let mut r = [7u8; 48];
        (r[0], r[1], r[3], r[4]) = (2, 0x0f, 10, 20);
        assert_eq!(take(&mut r), Some([20, 10]));
        assert_eq!((r[1], r[3], r[4], r[2], r[11]), (0x0c, 0, 0, 7, 7));
        assert_eq!(take(&mut r), None, "a report of ours, without motors");
    }

    #[test]
    fn a_system_calls_stub() {
        assert!(stub(&[0x4c, 0x8b, 0xd1, 0xb8, 0x08, 0x00, 0x00, 0x00]));
        assert!(!stub(&[0xe9, 0, 0, 0, 0, 0, 0, 0]) && !stub(&[0x4c, 0x8b, 0xd1]));
    }

    #[test]
    fn the_hook_sees_this_process_write() {
        install();
        let path = std::env::temp_dir().join("dualsense-speaker-ntwrite.txt");
        std::fs::write(&path, b"through the hook").unwrap();
        assert_eq!(std::fs::read(&path).unwrap(), b"through the hook");
        let _ = std::fs::remove_file(path);
    }

    #[test]
    fn alike_on_both_sides_and_stopping() {
        let mut t = Tones::default();
        let mut out = vec![0.0f32; 4 * 4800];
        t.add([0.0; 2], &mut out);
        assert!(out.iter().all(|&s| s == 0.0));
        t.add([1.0, 0.0], &mut out);
        assert!(out.chunks(4).all(|o| o[0] == 0.0 && o[1] == 0.0 && o[2] == o[3]) && out.iter().any(|s| s.abs() > 0.4));
        t.add([0.0; 2], &mut out);
        assert!(!t.running([0.0; 2]));
    }
}
