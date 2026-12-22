//! Code patches in the title: each compares what is there before it writes. Ported, shortened, from LARP's
//! `larp-loader/src/detour.rs` (GPL-3.0-or-later).
use std::sync::Mutex;
use windows::Win32::System::Diagnostics::Debug::{FlushInstructionCache, WriteProcessMemory};
use windows::Win32::System::Memory::*;
use windows::Win32::System::Threading::GetCurrentProcess;

const SLOT: usize = 64;
const PAGE: usize = 0x1000;
/// Our page near the title and how much of it is used.
static NEAR: Mutex<(usize, usize)> = Mutex::new((0, 0));

/// # Safety
/// Mapped memory.
pub unsafe fn is(target: usize, bytes: &[u8]) -> bool {
    // SAFETY: the caller's.
    unsafe { std::slice::from_raw_parts(target as *const u8, bytes.len()) == bytes }
}

/// Writes over the image. Through the system, so that a launcher still setting the pages up makes it fail, not crash.
/// # Safety
/// Mapped memory no thread is running or reading half of.
pub unsafe fn write(target: usize, new: &[u8]) -> Result<(), String> {
    // SAFETY: the caller's; the protection is given back.
    unsafe {
        let mut old = PAGE_PROTECTION_FLAGS(0);
        VirtualProtect(target as *const _, new.len(), PAGE_EXECUTE_READWRITE, &mut old).map_err(|e| e.to_string())?;
        let wrote = WriteProcessMemory(GetCurrentProcess(), target as *const _, new.as_ptr().cast(), new.len(), None).map_err(|e| e.to_string());
        let _ = VirtualProtect(target as *const _, new.len(), old, &mut old);
        let _ = FlushInstructionCache(GetCurrentProcess(), Some(target as *const _), new.len());
        wrote?;
        if !is(target, new) { return Err(format!("{target:#x} did not keep what was written")); }
    }
    Ok(())
}

/// `code` in a page of ours within a 32-bit jump of `target`.
pub fn near(target: usize, code: &[u8]) -> Result<usize, String> {
    assert!(code.len() <= SLOT);
    let mut page = NEAR.lock().unwrap_or_else(|e| e.into_inner());
    if page.0 == 0 || page.0.abs_diff(target) > 0x6000_0000 || page.1 + SLOT > PAGE {
        let start = target & !0xffff;
        let found = (1..0x4000usize).flat_map(|k| [start.checked_sub(k << 16), start.checked_add(k << 16)]).flatten().find_map(|at| {
            // SAFETY: a new allocation at a free address, or null.
            let p = unsafe { VirtualAlloc(Some(at as *const _), PAGE, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READ) };
            (!p.is_null()).then_some(p as usize)
        });
        *page = (found.ok_or("no free page near the title")?, 0);
    }
    let at = page.0 + page.1;
    // SAFETY: a slot of ours nobody runs yet.
    unsafe { write(at, code)? };
    page.1 += SLOT;
    Ok(at)
}

fn relay(target: usize, hook: usize) -> Result<usize, String> {
    let mut code = vec![0xff, 0x25, 0, 0, 0, 0];
    code.extend_from_slice(&(hook as u64).to_le_bytes());
    near(target, &code)
}
fn displacement(end: usize, to: usize) -> Result<[u8; 4], String> {
    i32::try_from(to as i64 - end as i64).map(i32::to_le_bytes).map_err(|_| "out of reach".into())
}

/// Puts `to` in the branch `old` (`call rel32`, or a six-byte `jcc rel32`) at `target`.
/// # Safety
/// As [`write`]; `to` takes what the branch's target took.
pub unsafe fn branch(target: usize, old: &[u8], to: usize) -> Result<(), String> {
    let mut new = old.to_vec();
    let n = new.len();
    new[n - 4..].copy_from_slice(&displacement(target + n, relay(target, to)?)?);
    // SAFETY: the caller's.
    unsafe { if is(target, old) { write(target, &new) } else { Err(format!("other code at {target:#x}")) } }
}

/// The function a `call rel32` at `target` calls.
/// # Safety
/// Mapped code.
pub unsafe fn called(target: usize) -> Option<usize> {
    // SAFETY: the caller's.
    unsafe { (*(target as *const u8) == 0xe8).then(|| (target + 5).wrapping_add_signed(((target + 1) as *const i32).read_unaligned() as isize)) }
}

/// What is at a function's entry.
#[derive(Debug, PartialEq, Eq, Clone, Copy)]
pub enum Entry { Original, Hooked(usize), Other }

/// # Safety
/// Mapped code.
pub unsafe fn entry(target: usize, prologue: &[u8]) -> Entry {
    // SAFETY: the caller's.
    unsafe {
        if is(target, prologue) { return Entry::Original; }
        if *(target as *const u8) != 0xe9 { return Entry::Other; }
        let to = ((target + 1) as *const i32).read_unaligned();
        Entry::Hooked((target + 5).wrapping_add_signed(to as isize))
    }
}

/// `hook` in front of the function; gives what to call for what was there (another hook included).
/// # Safety
/// As [`write`]; `prologue` is whole, position-independent instructions.
pub unsafe fn detour(target: usize, prologue: &[u8], hook: usize, original: &std::sync::atomic::AtomicUsize) -> Result<Entry, String> {
    // SAFETY: the caller's.
    unsafe {
        let was = entry(target, prologue);
        let next = match was {
            Entry::Other => return Err(format!("other code at {target:#x}")),
            Entry::Hooked(next) => next,
            Entry::Original => {
                let mut code = prologue.to_vec();
                code.extend_from_slice(&[0xff, 0x25, 0, 0, 0, 0]);
                code.extend_from_slice(&((target + prologue.len()) as u64).to_le_bytes());
                near(target, &code)?
            }
        };
        original.store(next, std::sync::atomic::Ordering::Release);
        let mut new = vec![0xe9u8; 5];
        new[1..].copy_from_slice(&displacement(target + 5, relay(target, hook)?)?);
        write(target, &new)?;
        Ok(was)
    }
}
