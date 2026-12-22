//! The launcher's own imports: a hook there sees what the launcher asks of Windows, and nobody else's calls.
use crate::patch;
use std::sync::atomic::{AtomicUsize, Ordering::*};
use windows::Win32::Foundation::HANDLE;
use windows::Win32::System::LibraryLoader::GetModuleHandleW;

/// Puts `hook` in the program's import `name` and keeps what was there (Windows' function or another mod's hook) in `original`.
pub fn hook(name: &str, hook: usize, original: &AtomicUsize) -> Result<(), String> {
    // SAFETY: the mapped program's own headers and import tables, as Windows read them; the pointer is replaced whole.
    unsafe {
        let base = GetModuleHandleW(None).map_err(|e| e.to_string())?.0 as usize;
        let u32_at = |at: usize| (at as *const u32).read_unaligned() as usize;
        let mut entry = base + u32_at(base + u32_at(base + 0x3c) + 24 + 112 + 8);
        while u32_at(entry + 12) != 0 {
            let (names, places) = (u32_at(entry), u32_at(entry + 16));
            for i in (0..).map(|i| i * 8) {
                if names == 0 { break; }
                let what = *((base + names + i) as *const u64);
                if what == 0 { break; }
                if what >> 63 == 0 && std::ffi::CStr::from_ptr((base + what as usize + 2) as *const i8).to_bytes() == name.as_bytes() {
                    let place = base + places + i;
                    original.store(*(place as *const usize), Release);
                    return patch::write(place, &hook.to_le_bytes());
                }
            }
            entry += 20;
        }
    }
    Err(format!("the launcher does not import {name}"))
}

/// The handle is a DualSense's. Asked of Windows once for each handle in a row.
pub fn dualsense(handle: HANDLE) -> bool {
    use windows::Win32::Devices::HumanInterfaceDevice::{HIDD_ATTRIBUTES, HidD_GetAttributes};
    thread_local!(static LAST: std::cell::Cell<(usize, bool)> = const { std::cell::Cell::new((0, false)) });
    let (last, was) = LAST.get();
    if last == handle.0 as usize { return was; }
    let mut a = HIDD_ATTRIBUTES { Size: size_of::<HIDD_ATTRIBUTES>() as u32, ..Default::default() };
    // SAFETY: a query; a handle of another kind fails.
    let is = unsafe { HidD_GetAttributes(handle, &mut a) } && a.VendorID == 0x054c && matches!(a.ProductID, 0x0ce6 | 0x0df2);
    LAST.set((handle.0 as usize, is));
    is
}
