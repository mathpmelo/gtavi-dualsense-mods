//! The game's image in this process, however the launcher mapped it.
use windows::Win32::System::Memory::*;

pub const TIMESTAMP: u32 = 0x6af7_83d4;
pub const SIZE: u32 = 0x0b06_d000;

/// # Safety
/// `base` starts a readable region of `len` bytes.
unsafe fn is_title(base: usize, len: usize) -> bool {
    if len < 0x400 { return false; }
    // SAFETY: inside the region.
    unsafe {
        if *(base as *const u16) != 0x5a4d { return false; }
        let pe = *((base + 0x3c) as *const u32) as usize;
        if pe + 0x60 > len { return false; }
        let at = |o: usize| ((base + pe + o) as *const u32).read_unaligned();
        at(0) == 0x4550 && at(8) == TIMESTAMP && at(0x50) == SIZE
    }
}

/// Where the image is, once it is mapped.
pub fn find() -> Option<usize> {
    let mut at = 0x1_0000usize;
    let mut info = MEMORY_BASIC_INFORMATION::default();
    // SAFETY: a query; only committed, readable memory is read.
    while at < 0x7fff_ffff_0000 && unsafe { VirtualQuery(Some(at as *const _), &mut info, size_of_val(&info)) } != 0 {
        let (base, len) = (info.BaseAddress as usize, info.RegionSize);
        let readable = info.Protect.0 & (PAGE_GUARD.0 | PAGE_NOACCESS.0) == 0 && info.Protect.0 != 0 && info.Protect != PAGE_EXECUTE;
        if info.State == MEM_COMMIT && readable && info.AllocationBase as usize == base && unsafe { is_title(base, len) } {
            return Some(base);
        }
        at = base + len;
    }
    None
}

/// Whether `at` is code in a module other than the game (the other mod's hook).
pub fn ours(at: usize) -> bool {
    use windows::Win32::System::LibraryLoader::*;
    let mut m = windows::Win32::Foundation::HMODULE::default();
    // SAFETY: a query by address.
    at != 0 && unsafe { GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, windows::core::PCWSTR(at as *const _), &mut m) }.is_ok()
        && unsafe { GetModuleHandleW(None) }.is_ok_and(|exe| exe != m)
}

/// Waits for the game's image, then for `ready` of it: the launcher may still be copying and relocating it. None after two minutes.
pub fn wait(ready: impl Fn(usize) -> bool) -> Option<usize> {
    let start = std::time::Instant::now();
    while start.elapsed().as_secs() < 120 {
        if let Some(base) = find() && ready(base) { return Some(base); }
        std::thread::sleep(std::time::Duration::from_millis(10));
    }
    None
}
