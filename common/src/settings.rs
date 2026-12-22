//! A `key = value` file beside the mod, made with its defaults when it is not there and read again when it changes.
use std::collections::HashMap;
use std::time::SystemTime;

#[derive(Default)]
pub struct Settings { values: HashMap<String, String>, read: Option<SystemTime> }

pub fn parse(text: &str) -> HashMap<String, String> {
    text.lines().map(|l| l.split(['#', ';']).next().unwrap_or("")).filter_map(|l| l.split_once('=')).map(|(k, v)| (k.trim().to_lowercase(), v.trim().to_lowercase())).collect()
}
impl Settings {
    /// Reads the file if it is new; whether it was.
    pub fn refresh(&mut self, defaults: &str) -> bool {
        let path = crate::file("ini");
        if !path.exists() { let _ = std::fs::write(&path, defaults); }
        let when = std::fs::metadata(&path).and_then(|m| m.modified()).ok();
        if when.is_some() && when == self.read { return false; }
        self.values = parse(&std::fs::read_to_string(&path).unwrap_or_default());
        self.read = when;
        true
    }
    pub fn number(&self, key: &str, default: f32, range: std::ops::RangeInclusive<f32>) -> f32 {
        self.values.get(key).and_then(|v| v.parse::<f32>().ok()).filter(|v| v.is_finite()).unwrap_or(default).clamp(*range.start(), *range.end())
    }
    pub fn on(&self, key: &str, default: bool) -> bool {
        match self.values.get(key).map(String::as_str) { Some("1" | "on" | "yes" | "true" | "sim") => true, Some("0" | "off" | "no" | "false" | "nao" | "não") => false, _ => default }
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn a_file_with_comments() {
        let v = super::parse("# top\n[x]\nVolume = 30 ; percent\nradio=on\n");
        assert_eq!((v["volume"].as_str(), v["radio"].as_str(), v.len()), ("30", "on", 2));
    }
}
