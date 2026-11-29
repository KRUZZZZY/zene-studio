//! What a rendered file is, read from its own bytes (Q050-513): the container its first bytes name,
//! the duration its header states (WAV through [`crate::wav`], FLAC's STREAMINFO, Ogg Vorbis' last
//! granule position), and its SHA-256, which the engine also reports for the file it wrote
//! (`render.render`'s `sha256`), so a file on disk can be told from an older one of the same name.
//!
//! Std only. MP3 is recognised (an ID3 tag or a frame sync) but its duration is not read: that needs
//! a frame walk this module does not do, and the export check says so instead of guessing.

use std::io::Read;
use std::path::Path;

/// The audio container `b` starts with: `wav`, `flac`, `ogg`, `mp3`, or `None`.
pub fn sniff(b: &[u8]) -> Option<&'static str> {
    if b.len() >= 12 && &b[0..4] == b"RIFF" && &b[8..12] == b"WAVE" {
        Some("wav")
    } else if b.starts_with(b"fLaC") {
        Some("flac")
    } else if b.starts_with(b"OggS") {
        Some("ogg")
    } else if b.starts_with(b"ID3") || (b.len() >= 2 && b[0] == 0xFF && b[1] & 0xE0 == 0xE0) {
        Some("mp3")
    } else {
        None
    }
}

/// Sample rate, channels and length of an encoded file, as its header states them.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct StreamInfo {
    pub sample_rate: u32,
    pub channels: u16,
    pub frames: u64,
}

impl StreamInfo {
    pub fn duration_s(&self) -> f64 {
        if self.sample_rate == 0 { 0.0 } else { self.frames as f64 / self.sample_rate as f64 }
    }
}

/// FLAC: the STREAMINFO block that must follow the `fLaC` marker (RFC 9639, section 8.2).
pub fn flac_info(b: &[u8]) -> Option<StreamInfo> {
    if !b.starts_with(b"fLaC") || b.len() < 8 + 34 || b[4] & 0x7F != 0 {
        return None;
    }
    let s = &b[8..8 + 34];
    // Bytes 10..18: sample rate (20 bits), channels - 1 (3), bits - 1 (5), total samples (36).
    let rate = (u32::from(s[10]) << 12) | (u32::from(s[11]) << 4) | (u32::from(s[12]) >> 4);
    let channels = ((s[12] >> 1) & 0x07) as u16 + 1;
    let total = (u64::from(s[13] & 0x0F) << 32) | u64::from(u32::from_be_bytes([s[14], s[15], s[16], s[17]]));
    Some(StreamInfo { sample_rate: rate, channels, frames: total })
}

/// Ogg Vorbis: the rate and channels of the identification header (the first packet) and the
/// granule position of the last page, which for Vorbis is the stream's length in frames.
pub fn ogg_vorbis_info(b: &[u8]) -> Option<StreamInfo> {
    if !b.starts_with(b"OggS") || b.len() < 27 {
        return None;
    }
    let segments = b[26] as usize;
    let body = 27 + segments;
    let id = b.get(body..body + 16)?;
    if &id[0..7] != b"\x01vorbis" {
        return None;
    }
    let channels = id[11] as u16;
    let rate = u32::from_le_bytes([id[12], id[13], id[14], id[15]]);
    // The last page: the last "OggS" whose header fits, read backwards from the end.
    let mut i = b.len().checked_sub(27)?;
    loop {
        if &b[i..i + 4] == b"OggS" && b[i + 4] == 0 {
            let g = u64::from_le_bytes(b[i + 6..i + 14].try_into().ok()?);
            return (g != u64::MAX).then_some(StreamInfo { sample_rate: rate, channels, frames: g });
        }
        i = i.checked_sub(1)?;
    }
}

/// The SHA-256 of a file, lower-case hex (as the engine writes it).
pub fn sha256_file(path: &Path) -> std::io::Result<String> {
    let mut f = std::fs::File::open(path)?;
    let mut h = Sha256::new();
    let mut buf = vec![0u8; 1 << 16];
    loop {
        let n = f.read(&mut buf)?;
        if n == 0 {
            break;
        }
        h.update(&buf[..n]);
    }
    Ok(h.hex())
}

/// SHA-256 (FIPS 180-4), streaming. Only for checking files against the engine's reports.
pub struct Sha256 {
    state: [u32; 8],
    block: [u8; 64],
    filled: usize,
    length: u64,
}

const K: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe,
    0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7,
    0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
    0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

impl Default for Sha256 {
    fn default() -> Self {
        Self::new()
    }
}

impl Sha256 {
    pub fn new() -> Sha256 {
        Sha256 { state: [0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19], block: [0; 64], filled: 0, length: 0 }
    }

    pub fn update(&mut self, mut data: &[u8]) {
        self.length += data.len() as u64;
        while !data.is_empty() {
            let take = (64 - self.filled).min(data.len());
            self.block[self.filled..self.filled + take].copy_from_slice(&data[..take]);
            self.filled += take;
            data = &data[take..];
            if self.filled == 64 {
                let block = self.block;
                self.compress(&block);
                self.filled = 0;
            }
        }
    }

    fn compress(&mut self, block: &[u8; 64]) {
        let mut w = [0u32; 64];
        for (i, c) in block.chunks_exact(4).enumerate() {
            w[i] = u32::from_be_bytes([c[0], c[1], c[2], c[3]]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16].wrapping_add(s0).wrapping_add(w[i - 7]).wrapping_add(s1);
        }
        let mut v = self.state;
        for i in 0..64 {
            let s1 = v[4].rotate_right(6) ^ v[4].rotate_right(11) ^ v[4].rotate_right(25);
            let ch = (v[4] & v[5]) ^ (!v[4] & v[6]);
            let t1 = v[7].wrapping_add(s1).wrapping_add(ch).wrapping_add(K[i]).wrapping_add(w[i]);
            let s0 = v[0].rotate_right(2) ^ v[0].rotate_right(13) ^ v[0].rotate_right(22);
            let maj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
            let t2 = s0.wrapping_add(maj);
            v = [t1.wrapping_add(t2), v[0], v[1], v[2], v[3].wrapping_add(t1), v[4], v[5], v[6]];
        }
        for (s, x) in self.state.iter_mut().zip(v) {
            *s = s.wrapping_add(x);
        }
    }

    pub fn hex(mut self) -> String {
        let bits = self.length.wrapping_mul(8);
        self.update(&[0x80]);
        while self.filled != 56 {
            self.update(&[0]);
        }
        self.update(&bits.to_be_bytes());
        self.state.iter().map(|w| format!("{w:08x}")).collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sha(b: &[u8]) -> String {
        let mut h = Sha256::new();
        h.update(b);
        h.hex()
    }

    #[test]
    fn sha256_matches_the_standard_vectors() {
        assert_eq!(sha(b""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        assert_eq!(sha(b"abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        assert_eq!(sha(b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
        // Split across blocks in odd pieces: the same digest.
        let data: Vec<u8> = (0..1000u32).map(|i| (i * 7) as u8).collect();
        let mut h = Sha256::new();
        for c in data.chunks(13) {
            h.update(c);
        }
        assert_eq!(h.hex(), sha(&data));
    }

    #[test]
    fn containers_and_header_durations_are_read_from_the_bytes() {
        let wav = crate::wav::pcm_bytes(&[0; 8], 2, 44100, 16);
        assert_eq!(sniff(&wav), Some("wav"));
        assert_eq!(sniff(b"ID3\x04"), Some("mp3"));
        assert_eq!(sniff(&[0xFF, 0xFB, 0xA0]), Some("mp3"));
        assert_eq!(sniff(b"hello world!"), None);
        // FLAC: STREAMINFO for 48 kHz, 2 channels, 16 bits, 96,000 samples (2.0 s).
        let mut flac = b"fLaC\x80\x00\x00\x22".to_vec();
        let mut si = [0u8; 34];
        let (rate, ch, bps, total) = (48_000u64, 2u64, 16u64, 96_000u64);
        let packed: u64 = (rate << 44) | ((ch - 1) << 41) | ((bps - 1) << 36) | total;
        si[10..18].copy_from_slice(&packed.to_be_bytes());
        flac.extend_from_slice(&si);
        assert_eq!(sniff(&flac), Some("flac"));
        let i = flac_info(&flac).unwrap();
        assert_eq!((i.sample_rate, i.channels, i.frames), (48_000, 2, 96_000));
        assert!((i.duration_s() - 2.0).abs() < 1e-9);
        // Ogg Vorbis: an identification page and a last page whose granule is 88,200 (2.0 s at 44.1 kHz).
        let page = |granule: u64, body: &[u8]| {
            let mut p = b"OggS\x00\x00".to_vec();
            p.extend_from_slice(&granule.to_le_bytes());
            p.extend_from_slice(&[0; 12]);
            p.push(1);
            p.push(body.len() as u8);
            p.extend_from_slice(body);
            p
        };
        let mut id = b"\x01vorbis\x00\x00\x00\x00\x02".to_vec();
        id.extend_from_slice(&44_100u32.to_le_bytes());
        id.extend_from_slice(&[0; 13]);
        let mut ogg = page(0, &id);
        ogg.extend(page(4096, b"audio"));
        ogg.extend(page(88_200, b"last"));
        assert_eq!(sniff(&ogg), Some("ogg"));
        let o = ogg_vorbis_info(&ogg).unwrap();
        assert_eq!((o.sample_rate, o.channels, o.frames), (44_100, 2, 88_200));
        // Truncated or foreign bytes are None, never a panic.
        assert!(flac_info(b"fLaC").is_none() && ogg_vorbis_info(b"OggS").is_none() && ogg_vorbis_info(&flac).is_none());
    }
}
