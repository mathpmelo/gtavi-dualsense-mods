//! The DualSense's HID device, opened beside whoever else has it.
use std::ffi::c_void;
use windows::Win32::Devices::DeviceAndDriverInstallation::*;
use windows::Win32::Devices::HumanInterfaceDevice::*;
use windows::Win32::Foundation::*;
use windows::Win32::Storage::FileSystem::*;
use windows::core::PCWSTR;

pub struct Pad { handle: HANDLE, pub bluetooth: bool }
// SAFETY: a file handle.
unsafe impl Send for Pad {}
impl Drop for Pad {
    fn drop(&mut self) {
        // SAFETY: ours.
        let _ = unsafe { CloseHandle(self.handle) };
    }
}

impl Pad {
    pub fn open() -> Option<Pad> {
        // SAFETY: the set-up API's own enumeration, with buffers of ours.
        unsafe {
            let guid = HidD_GetHidGuid();
            let set = SetupDiGetClassDevsW(Some(&guid), PCWSTR::null(), None, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE).ok()?;
            let mut found = None;
            for i in 0.. {
                let mut interface = SP_DEVICE_INTERFACE_DATA { cbSize: size_of::<SP_DEVICE_INTERFACE_DATA>() as u32, ..Default::default() };
                if SetupDiEnumDeviceInterfaces(set, None, &guid, i, &mut interface).is_err() { break; }
                let mut room = [0u64; 256];
                let detail = room.as_mut_ptr().cast::<SP_DEVICE_INTERFACE_DETAIL_DATA_W>();
                (*detail).cbSize = size_of::<SP_DEVICE_INTERFACE_DETAIL_DATA_W>() as u32;
                if SetupDiGetDeviceInterfaceDetailW(set, &interface, Some(detail), size_of_val(&room) as u32, None, None).is_err() { continue; }
                found = Self::at(PCWSTR((&raw const (*detail).DevicePath).cast()));
                if found.is_some() { break; }
            }
            let _ = SetupDiDestroyDeviceInfoList(set);
            found
        }
    }
    unsafe fn at(path: PCWSTR) -> Option<Pad> {
        // SAFETY: a path from the enumeration.
        unsafe {
            let name = path.to_string().ok()?.to_lowercase();
            if !name.contains("054c") || !(name.contains("0ce6") || name.contains("0df2")) { return None; }
            let handle = CreateFileW(path, GENERIC_READ.0 | GENERIC_WRITE.0, FILE_SHARE_READ | FILE_SHARE_WRITE, None, OPEN_EXISTING, FILE_FLAGS_AND_ATTRIBUTES(0), None).ok()?;
            let mut pad = Pad { handle, bluetooth: false };
            let mut data = PHIDP_PREPARSED_DATA::default();
            if !HidD_GetPreparsedData(handle, &mut data) { return None; }
            let mut caps = HIDP_CAPS::default();
            let _ = HidP_GetCaps(data, &mut caps);
            HidD_FreePreparsedData(data);
            // 64 bytes in by cable, 78 by Bluetooth.
            pad.bluetooth = caps.InputReportByteLength > 64;
            (caps.InputReportByteLength >= 64).then_some(pad)
        }
    }
    /// The next report, waiting for it.
    pub fn read(&self, report: &mut [u8; 78]) -> Option<usize> {
        let mut n = 0;
        // SAFETY: our handle and buffer.
        unsafe { ReadFile(self.handle, Some(report), Some(&mut n), None) }.ok()?;
        Some(n as usize)
    }
    /// The pad's sound on its speaker (or back on its own choice), by cable; its lights, rumble and triggers are not named, so
    /// they stay.
    pub fn speaker(&self, on: bool) -> bool {
        let report = speaker_report(on);
        let mut n = 0;
        // SAFETY: our handle and buffer.
        !self.bluetooth && unsafe { WriteFile(self.handle, Some(&report), Some(&mut n), None) }.is_ok()
    }
    pub fn raw(&self) -> *mut c_void { self.handle.0 }
}

/// Report 2: the enable bits (0x80 the sound's path, 0x20 the speaker's volume), the volume and the path (3: the right channel on the
/// speaker).
pub fn speaker_report(on: bool) -> [u8; 48] {
    let mut r = [0u8; 48];
    r[0] = 2;
    r[1] = if on { 0x80 | 0x20 } else { 0x80 };
    if on { r[6] = 0x64; r[8] = 0x30; }
    r
}
