//! Measurements of a rendered WAV file, for the playback evidence (Q050-508): duration, peak and RMS
//! over the whole file, and how many 100 ms windows are not silent.
//!
//! This is the proof that what the transport plays is not silence: an OFFLINE render of the same
//! project and range, measured from the file. It is never a claim that anything was audible: in
//! the tests the engine runs on its Dummy device and no sound is played anywhere.
//!
//! Reads RIFF/WAVE with PCM 8/16/24/32-bit integer or 32/64-bit float samples, including
//! `WAVE_FORMAT_EXTENSIBLE`. Std only.

use std::path::Path;

/// A 100 ms window counts as sound when its RMS (over every channel) is above this, -60 dBFS.
pub const SILENCE_RMS: f64 = 0.001;
pub const WINDOW_SECONDS: f64 = 0.1;

#[derive(Clone, Debug, PartialEq)]
pub struct WavStats {
    pub sample_rate: u32,
    pub channels: u16,
    /// `pcm16`, `pcm24`, `float32`, ...
    pub format: String,
    pub frames: u64,
    pub duration_s: f64,
    /// Largest absolute sample, 0..1 (full scale 1).
    pub peak: f64,
    pub rms: f64,
    pub windows: usize,
    pub non_silent_windows: usize,
    /// Start of the first non-silent window, seconds.
    pub first_sound_s: Option<f64>,
    /// RMS of each channel over the whole file (left, right, ...): a pan's effect (Q050-511).
    pub channel_rms: Vec<f64>,
}

impl WavStats {
    pub fn peak_dbfs(&self) -> f64 {
        dbfs(self.peak)
    }
    pub fn rms_dbfs(&self) -> f64 {
        dbfs(self.rms)
    }
    pub fn is_silent(&self) -> bool {
        self.non_silent_windows == 0
    }
    pub fn to_json(&self) -> serde_json::Value {
        serde_json::json!({
            "sample_rate": self.sample_rate, "channels": self.channels, "format": self.format, "frames": self.frames,
            "duration_s": self.duration_s, "peak": self.peak, "peak_dbfs": finite(self.peak_dbfs()), "rms": self.rms, "rms_dbfs": finite(self.rms_dbfs()),
            "channel_rms_dbfs": self.channel_rms.iter().map(|r| finite(dbfs(*r))).collect::<Vec<_>>(),
            "window_s": WINDOW_SECONDS, "silence_rms": SILENCE_RMS, "windows": self.windows, "non_silent_windows": self.non_silent_windows,
            "first_sound_s": self.first_sound_s,
        })
    }
}

fn finite(v: f64) -> serde_json::Value {
    if v.is_finite() { serde_json::json!(v) } else { serde_json::Value::Null }
}

pub fn dbfs(v: f64) -> f64 {
    if v <= 0.0 { f64::NEG_INFINITY } else { 20.0 * v.log10() }
}

pub fn analyze(path: &Path) -> Result<WavStats, String> {
    let bytes = std::fs::read(path).map_err(|e| format!("{}: {e}", path.display()))?;
    analyze_bytes(&bytes).map_err(|e| format!("{}: {e}", path.display()))
}

fn u16_at(b: &[u8], i: usize) -> u16 {
    u16::from_le_bytes([b[i], b[i + 1]])
}
fn u32_at(b: &[u8], i: usize) -> u32 {
    u32::from_le_bytes([b[i], b[i + 1], b[i + 2], b[i + 3]])
}

pub fn analyze_bytes(b: &[u8]) -> Result<WavStats, String> {
    if b.len() < 12 || &b[0..4] != b"RIFF" || &b[8..12] != b"WAVE" {
        return Err("not a RIFF/WAVE file".into());
    }
    let (mut fmt, mut data): (Option<&[u8]>, Option<&[u8]>) = (None, None);
    let mut i = 12;
    while i + 8 <= b.len() {
        let id = &b[i..i + 4];
        let len = u32_at(b, i + 4) as usize;
        let body = &b[i + 8..(i + 8 + len).min(b.len())];
        match id {
            b"fmt " => fmt = Some(body),
            b"data" => data = Some(body),
            _ => {}
        }
        i += 8 + len + (len & 1);
    }
    let fmt = fmt.filter(|f| f.len() >= 16).ok_or("no fmt chunk")?;
    let data = data.ok_or("no data chunk")?;
    let mut tag = u16_at(fmt, 0);
    let channels = u16_at(fmt, 2).max(1);
    let rate = u32_at(fmt, 4);
    let bits = u16_at(fmt, 14);
    if tag == 0xFFFE && fmt.len() >= 26 {
        tag = u16_at(fmt, 24); // the sub-format GUID starts with the format tag
    }
    let (format, width) = match (tag, bits) {
        (1, 8) => ("pcm8", 1),
        (1, 16) => ("pcm16", 2),
        (1, 24) => ("pcm24", 3),
        (1, 32) => ("pcm32", 4),
        (3, 32) => ("float32", 4),
        (3, 64) => ("float64", 8),
        _ => return Err(format!("unsupported sample format (tag {tag}, {bits} bits)")),
    };
    let sample = |s: &[u8]| -> f64 {
        match (tag, width) {
            (1, 1) => (s[0] as f64 - 128.0) / 128.0,
            (1, 2) => i16::from_le_bytes([s[0], s[1]]) as f64 / 32768.0,
            (1, 3) => (i32::from_le_bytes([0, s[0], s[1], s[2]]) >> 8) as f64 / 8_388_608.0,
            (1, 4) => i32::from_le_bytes([s[0], s[1], s[2], s[3]]) as f64 / 2_147_483_648.0,
            (3, 4) => f32::from_le_bytes([s[0], s[1], s[2], s[3]]) as f64,
            _ => f64::from_le_bytes([s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7]]),
        }
    };
    let frame_bytes = width * channels as usize;
    let frames = data.len() / frame_bytes;
    let per_window = ((rate as f64 * WINDOW_SECONDS) as usize).max(1);
    let (mut peak, mut sum) = (0f64, 0f64);
    let (mut windows, mut loud, mut first) = (0usize, 0usize, None);
    let (mut wsum, mut wn) = (0f64, 0usize);
    let mut csum = vec![0f64; channels as usize];
    for f in 0..frames {
        for c in 0..channels as usize {
            let at = f * frame_bytes + c * width;
            let v = sample(&data[at..at + width]);
            peak = peak.max(v.abs());
            sum += v * v;
            wsum += v * v;
            csum[c] += v * v;
        }
        wn += 1;
        if wn == per_window || f + 1 == frames {
            let rms = (wsum / (wn * channels as usize) as f64).sqrt();
            if rms > SILENCE_RMS {
                loud += 1;
                first.get_or_insert(windows as f64 * WINDOW_SECONDS);
            }
            windows += 1;
            wsum = 0.0;
            wn = 0;
        }
    }
    let n = (frames * channels as usize).max(1) as f64;
    Ok(WavStats {
        sample_rate: rate,
        channels,
        format: format.into(),
        frames: frames as u64,
        duration_s: if rate > 0 { frames as f64 / rate as f64 } else { 0.0 },
        peak,
        rms: (sum / n).sqrt(),
        windows,
        non_silent_windows: loud,
        first_sound_s: first,
        channel_rms: csum.iter().map(|x| (x / frames.max(1) as f64).sqrt()).collect(),
    })
}

/// A canonical PCM WAV file around `data`.
pub fn pcm_bytes(data: &[u8], channels: u16, rate: u32, bits: u16) -> Vec<u8> {
    let block = channels * bits / 8;
    let mut v = Vec::with_capacity(44 + data.len());
    v.extend_from_slice(b"RIFF");
    v.extend_from_slice(&(36 + data.len() as u32).to_le_bytes());
    v.extend_from_slice(b"WAVEfmt ");
    v.extend_from_slice(&16u32.to_le_bytes());
    v.extend_from_slice(&1u16.to_le_bytes());
    v.extend_from_slice(&channels.to_le_bytes());
    v.extend_from_slice(&rate.to_le_bytes());
    v.extend_from_slice(&(rate * block as u32).to_le_bytes());
    v.extend_from_slice(&block.to_le_bytes());
    v.extend_from_slice(&bits.to_le_bytes());
    v.extend_from_slice(b"data");
    v.extend_from_slice(&(data.len() as u32).to_le_bytes());
    v.extend_from_slice(data);
    v
}

#[cfg(test)]
mod tests {
    use super::*;

    fn wav(samples: &[i16], channels: u16, rate: u32) -> Vec<u8> {
        let data: Vec<u8> = samples.iter().flat_map(|s| s.to_le_bytes()).collect();
        pcm_bytes(&data, channels, rate, 16)
    }

    #[test]
    fn silence_and_a_tone_are_told_apart_by_window() {
        let rate = 8000;
        // 0.3 s of silence, then 0.2 s of a half-scale square wave, stereo.
        let mut s = vec![0i16; (rate as usize * 3 / 10) * 2];
        for i in 0..(rate as usize / 5) {
            let v = if (i / 10) % 2 == 0 { 16384 } else { -16384 };
            s.push(v);
            s.push(v);
        }
        let st = analyze_bytes(&wav(&s, 2, rate)).unwrap();
        assert_eq!((st.channels, st.sample_rate, st.format.as_str()), (2, rate, "pcm16"));
        assert!((st.duration_s - 0.5).abs() < 1e-9, "{}", st.duration_s);
        assert!((st.peak - 0.5).abs() < 1e-3);
        assert_eq!((st.windows, st.non_silent_windows), (5, 2));
        assert!((st.first_sound_s.unwrap() - 0.3).abs() < 1e-9);
        assert!((st.peak_dbfs() + 6.02).abs() < 0.05);
        let quiet = analyze_bytes(&wav(&[0; 1600], 1, rate)).unwrap();
        assert!(quiet.is_silent() && quiet.peak == 0.0 && quiet.rms_dbfs() == f64::NEG_INFINITY);
        assert!(quiet.to_json()["peak_dbfs"].is_null(), "-inf is written as null, never as a number");
    }

    #[test]
    fn malformed_files_are_errors_not_panics() {
        assert!(analyze_bytes(b"RIFF").is_err());
        assert!(analyze_bytes(b"RIFF\0\0\0\0WAVEjunk\x04\0\0\0abcd").is_err());
        let mut odd = wav(&[1, 2, 3], 1, 100);
        odd[20] = 7; // an unknown format tag
        assert!(analyze_bytes(&odd).unwrap_err().contains("unsupported"));
    }
}
