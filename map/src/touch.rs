//! Fingers on the DualSense's touchpad, as motions of the map. Ported from LARP/VODKA's touchpad.rs (GPL-3.0-or-later).
/// Its number and its place, 0 to 1 across and down.
type Finger = (u8, f32, f32);

/// The two fingers of a report, by cable (0x01) or Bluetooth (0x31).
pub fn fingers(report: &[u8]) -> Option<[Option<Finger>; 2]> {
    let at = match report.first()? {
        0x01 if report.len() >= 64 => 33,
        0x31 if report.len() >= 42 => 34,
        _ => return None,
    };
    let one = |r: &[u8]| {
        (r[0] & 0x80 == 0).then(|| {
            let x = u16::from(r[1]) | u16::from(r[2] & 15) << 8;
            let y = u16::from(r[2] >> 4) | u16::from(r[3]) << 4;
            (r[0] & 0x7f, f32::from(x) / 1919.0, f32::from(y) / 1079.0)
        })
    };
    Some([one(&report[at..at + 4]), one(&report[at + 4..at + 8])])
}

#[derive(Default, Clone, Copy, PartialEq, Debug)]
pub struct Motion {
    /// As a share of the touchpad.
    pub pan: [f32; 2],
    /// In a mouse wheel's units, 120 a notch, in is more.
    pub zoom: f32,
}

#[derive(Clone, Copy, PartialEq)]
enum Gesture {
    Waiting,
    Pinch,
    Slide,
}

enum Hand {
    Off,
    /// Down, but moving nothing until it is lifted.
    Ignored,
    One { id: u8, at: [f32; 2], moving: bool },
    Two { ids: [u8; 2], apart: f32, y: f32, gesture: Gesture },
}

pub struct Touch {
    hand: Hand,
    open: bool,
}

impl Touch {
    pub fn new() -> Self {
        Self { hand: Hand::Off, open: false }
    }

    /// A finger already down when the map opens, or a press of the pad, moves nothing until it is lifted.
    pub fn update(&mut self, fingers: [Option<Finger>; 2], click: bool, open: bool) -> Motion {
        let mut m = Motion::default();
        if open != self.open || click {
            self.open = open;
            self.hand = Hand::Ignored;
        }
        let (a, b) = match fingers {
            [Some(a), b] => (a, b),
            [None, Some(b)] => (b, None),
            [None, None] => {
                self.hand = Hand::Off;
                return m;
            }
        };
        if !open || matches!(self.hand, Hand::Ignored) {
            return m;
        }
        let Some(b) = b else {
            match &mut self.hand {
                Hand::One { id, at, moving } if *id == a.0 => {
                    let d = [a.1 - at[0], a.2 - at[1]];
                    if *moving || d[0].hypot(d[1]) >= 0.012 {
                        *moving = true;
                        *at = [a.1, a.2];
                        m.pan = d;
                    }
                }
                hand => *hand = Hand::One { id: a.0, at: [a.1, a.2], moving: false },
            }
            return m;
        };
        let dist = (b.1 - a.1).hypot((b.2 - a.2) * 1079.0 / 1919.0);
        let mid = (a.2 + b.2) / 2.0;
        match &mut self.hand {
            Hand::Two { ids, apart, y, gesture } if *ids == [a.0, b.0] || *ids == [b.0, a.0] => {
                // Whichever gesture leaves its dead zone first keeps the touch.
                if *gesture == Gesture::Waiting {
                    if (dist - *apart).abs() >= 0.025 {
                        *gesture = Gesture::Pinch;
                    } else if (mid - *y).abs() >= 0.03 {
                        *gesture = Gesture::Slide;
                    } else {
                        return m;
                    }
                }
                m.zoom = if *gesture == Gesture::Pinch { (dist - *apart) * 1100.0 } else { (*y - mid) * 720.0 };
                (*apart, *y) = (dist, mid);
            }
            hand => *hand = Hand::Two { ids: [a.0, b.0], apart: dist, y: mid, gesture: Gesture::Waiting },
        }
        m
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn one(x: f32, y: f32) -> [Option<Finger>; 2] {
        [Some((1, x, y)), None]
    }
    fn two(x: f32, x2: f32, y: f32) -> [Option<Finger>; 2] {
        [Some((1, x, y)), Some((2, x2, y))]
    }
    fn opened() -> Touch {
        let mut t = Touch::new();
        t.update([None, None], false, true);
        t
    }

    #[test]
    fn a_report() {
        let mut r = [0u8; 64];
        r[0] = 1;
        r[33..41].copy_from_slice(&[5, 0x7f, 0x77, 0x43, 0x80, 0, 0, 0]);
        let f = fingers(&r).unwrap();
        let a = f[0].unwrap();
        assert_eq!((a.0, f[1]), (5, None));
        assert!((a.1 - 1.0).abs() < 0.001 && (a.2 - 1.0).abs() < 0.001);
        assert!(fingers(&r[..10]).is_none());
    }

    #[test]
    fn one_finger_pans() {
        let mut t = opened();
        t.update(one(0.5, 0.5), false, true);
        assert_eq!(t.update(one(0.505, 0.5), false, true), Motion::default(), "a resting finger");
        let m = t.update(one(0.6, 0.4), false, true);
        assert!((m.pan[0] - 0.1).abs() < 1e-5 && (m.pan[1] + 0.1).abs() < 1e-5 && m.zoom == 0.0);
    }

    #[test]
    fn two_fingers_zoom() {
        let mut t = opened();
        t.update(two(0.4, 0.6, 0.5), false, true);
        assert!(t.update(two(0.3, 0.7, 0.5), false, true).zoom > 100.0, "apart: in");
        let mut t = opened();
        t.update(two(0.4, 0.6, 0.8), false, true);
        let m = t.update(two(0.4, 0.6, 0.3), false, true);
        assert!(m.zoom > 300.0 && m.pan == [0.0; 2], "up together: in");
    }

    #[test]
    fn nothing_before_a_lift_or_outside_the_map() {
        let mut t = Touch::new();
        t.update(one(0.2, 0.2), false, false);
        assert_eq!(t.update(one(0.8, 0.8), false, false), Motion::default());
        t.update(one(0.2, 0.2), false, true);
        assert_eq!(t.update(one(0.8, 0.8), false, true), Motion::default());
        t.update([None, None], false, true);
        t.update(one(0.2, 0.2), false, true);
        assert_ne!(t.update(one(0.8, 0.8), false, true), Motion::default());
    }
}
