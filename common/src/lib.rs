//! What the Rust mods share: the game's image, code patches, the controller, the settings file and the log.
pub mod hid;
pub mod imports;
pub mod map;
pub mod patch;
pub mod settings;
pub mod title;

use std::io::Write;
use std::path::PathBuf;
use std::sync::{Mutex, OnceLock};
use std::time::Instant;

static HOME: OnceLock<(PathBuf, &'static str)> = OnceLock::new();
static LOG: Mutex<Option<std::fs::File>> = Mutex::new(None);

/// Where the mod's own file is (`module` from `DllMain`) and its name: its settings and log go beside it.
pub fn at_home(module: usize, name: &'static str) {
    let mut path = [0u16; 1024];
    // SAFETY: this module's handle and a buffer of ours.
    let n = unsafe { windows::Win32::System::LibraryLoader::GetModuleFileNameW(Some(windows::Win32::Foundation::HMODULE(module as *mut _)), &mut path) } as usize;
    let dir = PathBuf::from(String::from_utf16_lossy(&path[..n])).parent().map(PathBuf::from).unwrap_or_default();
    let _ = HOME.set((dir.clone(), name));
    *LOG.lock().unwrap_or_else(|e| e.into_inner()) = std::fs::File::create(dir.join(format!("{name}.log"))).ok();
    log(&format!("{name} {} in {}", env!("CARGO_PKG_VERSION"), std::env::current_exe().unwrap_or_default().display()));
}

pub fn file(extension: &str) -> PathBuf {
    let (dir, name) = HOME.get().cloned().unwrap_or((PathBuf::new(), "dualsense"));
    dir.join(format!("{name}.{extension}"))
}

pub fn log(text: &str) {
    static START: OnceLock<Instant> = OnceLock::new();
    let t = START.get_or_init(Instant::now).elapsed().as_secs_f32();
    if let Some(f) = LOG.lock().unwrap_or_else(|e| e.into_inner()).as_mut() {
        let _ = writeln!(f, "{t:9.2} {text}");
    }
}

/// Milliseconds since the first call, from 1.
pub fn now_ms() -> u64 {
    static START: OnceLock<Instant> = OnceLock::new();
    START.get_or_init(Instant::now).elapsed().as_millis() as u64 + 1
}

/// `DllMain` for a mod: `start` on a thread of its own, after the loader.
#[macro_export]
macro_rules! mod_entry {
    ($name:literal, $start:path) => {
        #[unsafe(no_mangle)]
        extern "system" fn DllMain(module: usize, reason: u32, _: usize) -> i32 {
            if reason == 1 {
                std::thread::spawn(move || {
                    $crate::at_home(module, $name);
                    $start();
                });
            }
            1
        }
    };
}
