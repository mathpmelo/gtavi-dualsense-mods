//! Which voices are for the pad. The Xbox build plays a call on output selectors 0xC and 0xD and on one of eight dialogue slots
//! (0x6B-0x72), but people in the street use the same ones. A call is both within [`TOGETHER`] ms, first heard at most [`RING`] ms after
//! the ring or the dial tone (selector 6) and [`LINE`] ms after a line on the phone's route, and lasts with pauses of up to [`TAIL`] ms,
//! or of up to [`PAUSE`] ms while lines of that call are still to be said.
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering::Relaxed};

const RING: u64 = 3000;
const TOGETHER: u64 = 250;
const TAIL: u64 = 1500;
const LINE: u64 = 60_000;
const PAUSE: u64 = 60_000;
/// The route the game gives a call's lines of speech.
pub const PHONE: u32 = 0x000_877b9;
const SLOTS: std::ops::RangeInclusive<u32> = 0x6b..=0x72;
/// The police dispatcher's radio is a dialogue slot too, at a gain of 3.1 to 5.3; every other line there had at most 1.2.
const RADIO: f32 = 2.0;

pub struct Calls {
    ring: AtomicU64,
    speech: AtomicU64,
    slot: AtomicU64,
    call: AtomicU64,
    line: AtomicU64,
    lines: AtomicBool,
}

fn within(at: &AtomicU64, now: u64, ms: u64) -> bool {
    let at = at.load(Relaxed);
    at != 0 && now.saturating_sub(at) <= ms
}

pub fn radio(selector: u32, gain: f32) -> bool {
    SLOTS.contains(&selector) && gain >= RADIO
}

/// Twice the gain, as the PS5 gives selector 6; a dialogue slot's is already about 1, and more than this clips.
pub fn gain(selector: u32, gain: f32) -> f32 {
    if SLOTS.contains(&selector) { gain.min(0.8) } else { gain * 2.0 }
}

impl Calls {
    pub const fn new() -> Self {
        Self {
            ring: AtomicU64::new(0),
            speech: AtomicU64::new(0),
            slot: AtomicU64::new(0),
            call: AtomicU64::new(0),
            line: AtomicU64::new(0),
            lines: AtomicBool::new(false),
        }
    }

    /// Lines of speech are reported to [`Self::line`]: from then on a call needs one on the phone's route.
    pub fn lines_are_seen(&self) {
        self.lines.store(true, Relaxed);
    }

    pub fn line(&self, route: u32, now: u64) {
        if route == PHONE {
            self.line.store(now, Relaxed);
        }
    }

    /// A voice on `selector` at `now` (ms, from 1): whether it is a call's. `unsaid`: lines given for the last call are not over yet.
    pub fn heard(&self, selector: u32, now: u64, unsaid: impl Fn() -> bool) -> bool {
        let speech = matches!(selector, 0xc | 0xd);
        if selector == 6 {
            self.ring.store(now, Relaxed);
        }
        if !speech && !SLOTS.contains(&selector) {
            return false;
        }
        let (own, other) = if speech { (&self.speech, &self.slot) } else { (&self.slot, &self.speech) };
        own.store(now, Relaxed);
        let call = within(&self.call, now, TAIL);
        // Both silent, but not done.
        let paused = !call && within(&self.call, now, PAUSE) && unsaid();
        // That call is over: the next one has lines of its own.
        if !call && !paused && self.line.load(Relaxed) <= self.call.load(Relaxed) {
            self.line.store(0, Relaxed);
        }
        let phone = !self.lines.load(Relaxed) || within(&self.line, now, LINE);
        if within(other, now, TOGETHER) && (call || paused || phone && within(&self.ring, now, RING)) {
            self.call.store(now, Relaxed);
            return true;
        }
        call
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Whether any voice of `s` was a call's, all of them heard every 15 ms.
    fn any(c: &Calls, s: &[u32], from: u64, to: u64) -> bool {
        (from..to).step_by(15).fold(false, |sent, t| s.iter().fold(sent, |sent, &s| c.heard(s, t, || false) | sent))
    }

    #[test]
    fn only_a_call() {
        let c = Calls::new();
        assert!(!any(&c, &[0xc, 0xd], 1_000, 5_000) && !any(&c, &[0xc, 0xd, 0x71], 5_000, 9_000), "the street");
        any(&c, &[6], 10_000, 10_500);
        assert!(!any(&c, &[0xc, 0xd], 10_500, 14_000), "a message, then the street");
        any(&c, &[6], 20_000, 22_000);
        any(&c, &[0xc, 0xd, 0x70], 22_000, 22_030);
        assert!((22_030..30_000).step_by(15).all(|t| c.heard(0xc, t, || false) & c.heard(0x70, t, || false)), "one side");
        assert!((30_500..60_000).step_by(15).all(|t| c.heard(0xd, t, || false) & c.heard(0x6f, t, || false)), "the other, after a pause");
        assert!(!any(&c, &[0xc, 0xd], 62_000, 70_000) && !any(&c, &[0x6c], 70_000, 74_000), "the street again");
    }

    #[test]
    fn the_gps_over_people_talking_is_no_call() {
        let c = Calls::new();
        c.lines_are_seen();
        c.line(u32::MAX, 900);
        assert!(!any(&c, &[6, 0xc, 0x70], 1_000, 5_000));
        c.line(PHONE, 6_000);
        assert!(any(&c, &[6, 0xc, 0x70], 6_100, 9_000));
        assert!(!any(&c, &[6, 0xc, 0x70], 12_000, 15_000), "that call is over");
    }

    #[test]
    fn a_long_pause_in_a_call() {
        let c = Calls::new();
        c.lines_are_seen();
        c.line(PHONE, 1_000);
        assert!(any(&c, &[6, 0xc, 0x70], 1_100, 9_000));
        // Somebody in the street, with no slot, while both are silent; then the call goes on.
        assert!((12_000..20_000).step_by(15).all(|t| !c.heard(0xc, t, || true)));
        c.heard(0x6f, 30_000, || true);
        assert!(c.heard(0xd, 30_010, || true) && c.heard(0x6f, 30_015, || false), "on again");
        assert!(!any(&c, &[6, 0xc, 0x71], 35_000, 40_000), "over: its lines are said");
    }

    #[test]
    fn the_dispatcher() {
        assert!(radio(0x6c, 3.1) && !radio(0x6c, 1.2) && !radio(0xc, 5.0));
        assert_eq!((gain(0x6c, 5.3), gain(0x6c, 0.65), gain(6, 0.4)), (0.8, 0.65, 0.8));
    }
}
