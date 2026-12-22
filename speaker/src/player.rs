//! Plays the samples on channel 2 of the DualSense's USB sound device, in a shared stream of its own: a launcher's haptics are on 3 and 4.
use crate::{ON_MAP, SENT, VOLUME, lines, rumble, seen};
use pad_common::{hid::Pad, log, map};
use std::collections::VecDeque;
use std::sync::Mutex;
use std::sync::atomic::{AtomicBool, Ordering::*};
use std::time::{Duration, Instant};
use windows::Win32::Foundation::PROPERTYKEY;
use windows::Win32::Media::Audio::*;
use windows::Win32::System::Com::{StructuredStorage::PropVariantClear, *};
use windows::Win32::System::Variant::VT_LPWSTR;
use windows::core::{GUID, Result};

/// `PKEY_Device_FriendlyName`.
const NAME: PROPERTYKEY = PROPERTYKEY { fmtid: GUID::from_u128(0xa45c254e_df1c_4efd_8020_67d146a850e0), pid: 14 };
const FRAME: usize = 256;
/// The most samples kept waiting (50 ms), and how full the device is kept (25 ms).
const BACKLOG: usize = 2400;
const TARGET: u32 = 1200;
/// How full it is kept for the rumble alone (15 ms).
const HUM: u32 = 720;

static RING: Mutex<VecDeque<f32>> = Mutex::new(VecDeque::new());
static PLAYING: AtomicBool = AtomicBool::new(false);
/// A test sound waiting to be played, beside the game's.
static BEEP: Mutex<VecDeque<f32>> = Mutex::new(VecDeque::new());

/// Two short tones, low then high, as loud as the loudest voice: what the volume does, heard at once.
pub fn beep() {
    let tone = |hertz: f32, at: usize| (0..9600).map(move |i| {
        let t = (at + i) as f32 / 48_000.0;
        let edge = (i as f32 / 240.0).min((9600 - i) as f32 / 480.0).min(1.0);
        0.9 * edge * (std::f32::consts::TAU * hertz * t).sin()
    });
    let mut b = BEEP.lock().unwrap_or_else(|e| e.into_inner());
    b.clear();
    b.extend(tone(660.0, 0).chain(std::iter::repeat_n(0.0, 2400)).chain(tone(990.0, 0)));
}

/// Loud parts are rounded off instead of cut: up to 0.7 as it is, then towards 1.
pub fn soft(x: f32) -> f32 {
    let a = x.abs();
    if a <= 0.7 { x } else { x.signum() * (0.7 + 0.3 * ((a - 0.7) / 0.3).tanh()) }
}

fn ring() -> std::sync::MutexGuard<'static, VecDeque<f32>> {
    RING.lock().unwrap_or_else(|e| e.into_inner())
}

pub fn playing() -> bool {
    PLAYING.load(Relaxed)
}

/// A mixer frame, on the game's thread.
pub fn take(samples: &[f32]) {
    if !playing() {
        return;
    }
    let mut r = ring();
    if r.is_empty() && samples.iter().all(|&s| s == 0.0) {
        return;
    }
    r.extend(samples.iter().map(|&s| if s.is_finite() { s.clamp(-8.0, 8.0) } else { 0.0 }));
    let over = r.len().saturating_sub(BACKLOG);
    r.drain(..over);
}

pub fn run() {
    // SAFETY: COM on this thread of ours.
    if unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) }.is_err() {
        return log("no COM: nothing is played");
    }
    let mut said = false;
    loop {
        // SAFETY: COM calls with parameters of ours.
        match unsafe { find() } {
            Ok(Some(device)) => {
                said = false;
                // SAFETY: as above.
                if let Err(e) = unsafe { play(&device) } {
                    log(&format!("the pad's sound stopped ({e}); looking for it again"));
                }
                PLAYING.store(false, Release);
                ring().clear();
            }
            _ if !said => {
                said = true;
                log("no DualSense sound device: it needs the cable");
            }
            _ => {}
        }
        std::thread::sleep(Duration::from_secs(3));
    }
}

/// The controller's sound device: by its name, with 4 channels of floats at 48 kHz.
unsafe fn find() -> Result<Option<IMMDevice>> {
    // SAFETY: the caller's; what is read is freed.
    unsafe {
        let all: IMMDeviceEnumerator = CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)?;
        let list = all.EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE)?;
        for i in 0..list.GetCount()? {
            let device = list.Item(i)?;
            let Ok(mut value) = device.OpenPropertyStore(STGM_READ).and_then(|s| s.GetValue(&NAME)) else { continue };
            let v = &value.Anonymous.Anonymous;
            let name = if v.vt == VT_LPWSTR && !v.Anonymous.pwszVal.is_null() { v.Anonymous.pwszVal.to_string().unwrap_or_default() } else { String::new() };
            let _ = PropVariantClear(&mut value);
            if !name.contains("DualSense") && !name.contains("Wireless Controller") {
                continue;
            }
            let Ok(client) = device.Activate::<IAudioClient>(CLSCTX_ALL, None) else { continue };
            let Ok(format) = client.GetMixFormat() else { continue };
            let f = *format;
            CoTaskMemFree(Some(format as *const _));
            if f.nChannels == 4 && f.wBitsPerSample == 32 && f.nSamplesPerSec == 48_000 {
                return Ok(Some(device));
            }
        }
        Ok(None)
    }
}

unsafe fn play(device: &IMMDevice) -> Result<()> {
    // SAFETY: the caller's; the buffer is written only between its get and its release.
    unsafe {
        let client: IAudioClient = device.Activate(CLSCTX_ALL, None)?;
        let format = client.GetMixFormat()?;
        let made = client.Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 400_000, 0, format, None);
        CoTaskMemFree(Some(format as *const _));
        made?;
        let target = client.GetBufferSize()?.min(TARGET);
        let render: IAudioRenderClient = client.GetService()?;
        client.Start()?;
        let pad = Pad::open().filter(|p| !p.bluetooth);
        let set = pad.as_ref().is_some_and(|p| p.speaker(true));
        log(if set { "playing on the pad's speaker" } else { "playing, but the pad was not told to use its speaker" });
        PLAYING.store(true, Release);
        let (mut told, mut logged) = (Instant::now(), Instant::now());
        let (mut speaking, mut volume, mut peak) = (false, 0.0f32, 0.0f32);
        let mut tones = rumble::Tones::default();
        loop {
            std::thread::sleep(Duration::from_millis(3));
            // A launcher that sets the pad up again puts the path back; saying it once more costs nothing.
            if told.elapsed() > Duration::from_secs(5) {
                told = Instant::now();
                if let Some(p) = &pad {
                    p.speaker(true);
                }
            }
            if logged.elapsed() > Duration::from_secs(10) {
                logged = Instant::now();
                let [phone, call, police] = [0, 1, 2].map(|i: usize| SENT[i].swap(0, Relaxed));
                if phone + call + police > 0 {
                    log(&format!("voices to the pad: phone {phone}, call {call}, police {police}; loudest {peak:.2}"));
                }
                if let Some(text) = lines::news() {
                    log(&text);
                }
                if let Some(text) = seen() {
                    log(&text);
                }
                let taken = rumble::TAKEN.swap(0, Relaxed);
                if taken > 0 {
                    log(&format!("rumble reports turned into tones: {taken}"));
                }
                peak = 0.0;
            }
            let waiting = client.GetCurrentPadding()?;
            if waiting >= target {
                continue;
            }
            let mut r = ring();
            // Started with two mixer frames waiting, so that a voice does not run dry between them.
            speaking = speaking && !r.is_empty() || r.len() >= 2 * FRAME;
            let speeds = rumble::wanted();
            let hum = if tones.running(speeds) { HUM.saturating_sub(waiting) as usize } else { 0 };
            let mut beeps = BEEP.lock().unwrap_or_else(|e| e.into_inner());
            if !speaking && hum == 0 && beeps.is_empty() {
                continue;
            }
            let late = r.len().saturating_sub(target as usize + 3 * FRAME);
            r.drain(..late);
            let said = if speaking { r.len().min((target - waiting) as usize) } else { 0 };
            let samples: Vec<f32> = r.drain(..said).collect();
            let room = (target - waiting) as usize;
            let take = beeps.len().min(room);
            let test: Vec<f32> = beeps.drain(..take).collect();
            drop(beeps);
            let n = said.max(test.len()).max(hum.min(room));
            drop(r);
            let wanted = if map::open() && !ON_MAP.load(Relaxed) { 0.0 } else { f32::from_bits(VOLUME.load(Relaxed)) };
            let data = render.GetBuffer(n as u32)?;
            let out = std::slice::from_raw_parts_mut(data.cast::<f32>(), n * 4);
            out.fill(0.0);
            for (i, frame) in out.chunks_exact_mut(4).enumerate().take(samples.len().max(test.len())) {
                // A change of volume without a step.
                volume += (wanted - volume).clamp(-0.001, 0.001);
                let s = samples.get(i).copied().unwrap_or(0.0) + test.get(i).copied().unwrap_or(0.0);
                frame[1] = soft(s * volume);
                peak = peak.max(frame[1].abs());
            }
            tones.add(speeds, out);
            render.ReleaseBuffer(n as u32, 0)?;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn loud_parts_are_rounded_off() {
        assert_eq!(soft(0.5), 0.5);
        assert!(soft(2.4) < 1.0 && soft(2.4) > 0.95 && soft(-2.4) == -soft(2.4));
        assert!(soft(0.8) > 0.79 && soft(0.8) < 0.8);
    }

    #[test]
    fn the_test_sound_is_two_tones() {
        beep();
        let b = BEEP.lock().unwrap();
        assert_eq!(b.len(), 9600 * 2 + 2400);
        assert!(b.iter().all(|s| s.abs() <= 0.9) && b.iter().any(|s| s.abs() > 0.8));
    }
}
