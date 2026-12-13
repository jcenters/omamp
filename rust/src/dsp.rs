use std::f32::consts::PI;

use crate::model::EqSettings;

/// Second-order IIR biquad peaking filter per channel.
#[derive(Debug, Clone, Copy, Default)]
struct Biquad {
    b0: f32,
    b1: f32,
    b2: f32,
    a1: f32,
    a2: f32,
    z1_l: f32,
    z2_l: f32,
    z1_r: f32,
    z2_r: f32,
}

impl Biquad {
    fn peaking(freq_hz: f32, sample_rate: f32, q: f32, gain_db: f32) -> Self {
        let mut f = Self::default();
        f.set_peaking(freq_hz, sample_rate, q, gain_db);
        f
    }

    fn set_peaking(&mut self, freq_hz: f32, sample_rate: f32, q: f32, gain_db: f32) {
        if gain_db.abs() < 0.01 {
            self.b0 = 1.0;
            self.b1 = 0.0;
            self.b2 = 0.0;
            self.a1 = 0.0;
            self.a2 = 0.0;
            return;
        }
        let nyquist = sample_rate * 0.49;
        let clamped = freq_hz.clamp(20.0, nyquist);
        let a = 10.0_f32.powf(gain_db / 40.0);
        let w0 = 2.0 * PI * clamped / sample_rate;
        let cos_w0 = w0.cos();
        let alpha = w0.sin() / (2.0 * q);

        let b0 = 1.0 + alpha * a;
        let b1 = -2.0 * cos_w0;
        let b2 = 1.0 - alpha * a;
        let a0 = 1.0 + alpha / a;
        let a1 = -2.0 * cos_w0;
        let a2 = 1.0 - alpha / a;

        self.b0 = b0 / a0;
        self.b1 = b1 / a0;
        self.b2 = b2 / a0;
        self.a1 = a1 / a0;
        self.a2 = a2 / a0;
    }

    #[inline]
    fn process_stereo(&mut self, l: f32, r: f32) -> (f32, f32) {
        let out_l = self.b0 * l + self.z1_l;
        self.z1_l = self.b1 * l - self.a1 * out_l + self.z2_l;
        self.z2_l = self.b2 * l - self.a2 * out_l;

        let out_r = self.b0 * r + self.z1_r;
        self.z1_r = self.b1 * r - self.a1 * out_r + self.z2_r;
        self.z2_r = self.b2 * r - self.a2 * out_r;

        (out_l, out_r)
    }

    fn reset(&mut self) {
        self.z1_l = 0.0;
        self.z2_l = 0.0;
        self.z1_r = 0.0;
        self.z2_r = 0.0;
    }
}

pub const FFT_SIZE: usize = 512;
pub const SPECTRUM_BANDS: usize = 32;
const FFT_HOP_FRAMES: usize = 1536; // ~31.25 Hz at 48 kHz

/// Pure-Rust real-time DSP pipeline: 10-band biquad EQ, preamp, volume/balance,
/// stereo VU peak detector, and 32-band logarithmic FFT spectrum analyzer.
pub struct DspPipeline {
    sample_rate: f32,
    eq_enabled: bool,
    eq_is_flat: bool,
    preamp_gain: f32,
    filters: [Biquad; 10],
    hann_window: [f32; FFT_SIZE],
    band_bins: [(usize, usize); SPECTRUM_BANDS],
    fft_ring: [f32; FFT_SIZE],
    fft_pos: usize,
    frames_since_fft: usize,
    spectrum: [f32; SPECTRUM_BANDS],
    level_l: f32,
    level_r: f32,
}

impl DspPipeline {
    pub fn new(sample_rate: f32) -> Self {
        let mut filters = [Biquad::default(); 10];
        for (i, freq) in EqSettings::FREQUENCIES.iter().enumerate() {
            filters[i] = Biquad::peaking(*freq, sample_rate, 1.4, 0.0);
        }
        let mut hann_window = [0.0_f32; FFT_SIZE];
        for (i, slot) in hann_window.iter_mut().enumerate() {
            *slot = 0.5 * (1.0 - (2.0 * PI * i as f32 / (FFT_SIZE - 1) as f32).cos());
        }
        let half = FFT_SIZE / 2;
        let min_bin = 1.0_f32;
        let max_bin = (half - 1) as f32;
        let log_ratio = (max_bin / min_bin).ln();
        let mut band_bins = [(0usize, 1usize); SPECTRUM_BANDS];
        for (band, slot) in band_bins.iter_mut().enumerate() {
            let f0 = band as f32 / SPECTRUM_BANDS as f32;
            let f1 = (band + 1) as f32 / SPECTRUM_BANDS as f32;
            let b0 = (min_bin * (f0 * log_ratio).exp()).floor() as usize;
            let b1 = ((min_bin * (f1 * log_ratio).exp()).ceil() as usize)
                .max(b0 + 1)
                .min(half);
            *slot = (b0, b1);
        }
        Self {
            sample_rate,
            eq_enabled: true,
            eq_is_flat: true,
            preamp_gain: 1.0,
            filters,
            hann_window,
            band_bins,
            fft_ring: [0.0; FFT_SIZE],
            fft_pos: 0,
            frames_since_fft: FFT_HOP_FRAMES,
            spectrum: [0.0; SPECTRUM_BANDS],
            level_l: 0.0,
            level_r: 0.0,
        }
    }

    pub fn update_eq(&mut self, settings: &EqSettings) {
        self.eq_enabled = settings.enabled;
        let preamp_db = settings.preamp_db.clamp(-12.0, 12.0);
        self.preamp_gain = 10.0_f32.powf(preamp_db / 20.0);
        let mut flat = preamp_db.abs() < 0.01;
        for (i, &freq) in EqSettings::FREQUENCIES.iter().enumerate() {
            let db = settings.bands_db[i].clamp(-12.0, 12.0);
            if db.abs() >= 0.01 {
                flat = false;
            }
            self.filters[i].set_peaking(freq, self.sample_rate, 1.4, db);
        }
        self.eq_is_flat = flat;
    }

    pub fn reset(&mut self) {
        for f in &mut self.filters {
            f.reset();
        }
        self.fft_ring = [0.0; FFT_SIZE];
        self.fft_pos = 0;
        self.frames_since_fft = FFT_HOP_FRAMES;
        self.spectrum = [0.0; SPECTRUM_BANDS];
        self.level_l = 0.0;
        self.level_r = 0.0;
    }

    /// Processes interleaved stereo f32 samples in-place, updating spectrum and VU levels.
    pub fn process_interleaved(
        &mut self,
        samples: &mut [f32],
        volume: f32,
        muted: bool,
        balance: f32,
    ) {
        let vol = if muted { 0.0 } else { volume.clamp(0.0, 1.5) };
        let bal = balance.clamp(-1.0, 1.0);
        let gain_l = vol * if bal > 0.0 { 1.0 - bal } else { 1.0 };
        let gain_r = vol * if bal < 0.0 { 1.0 + bal } else { 1.0 };
        let apply_eq = self.eq_enabled && !self.eq_is_flat;

        let mut peak_l = 0.0_f32;
        let mut peak_r = 0.0_f32;
        let mut frames = 0usize;

        for frame in samples.chunks_exact_mut(2) {
            let mut l = frame[0];
            let mut r = frame[1];

            if apply_eq {
                l *= self.preamp_gain;
                r *= self.preamp_gain;
                for f in &mut self.filters {
                    (l, r) = f.process_stereo(l, r);
                }
            }

            // Capture pre-mute visual level scaled gently by volume so visualizer breathes naturally.
            let vis_l = (l * gain_l).clamp(-1.0, 1.0);
            let vis_r = (r * gain_r).clamp(-1.0, 1.0);
            frame[0] = vis_l;
            frame[1] = vis_r;

            peak_l = peak_l.max(vis_l.abs());
            peak_r = peak_r.max(vis_r.abs());

            self.fft_ring[self.fft_pos] = 0.5 * (vis_l + vis_r);
            self.fft_pos = (self.fft_pos + 1) % FFT_SIZE;
            frames += 1;
        }

        // Smooth VU decay.
        self.level_l = peak_l.max(self.level_l * 0.82);
        self.level_r = peak_r.max(self.level_r * 0.82);
        self.frames_since_fft += frames;
        if self.frames_since_fft >= FFT_HOP_FRAMES {
            self.frames_since_fft = 0;
            self.recompute_spectrum();
        }
    }

    pub fn decay_idle(&mut self) {
        if self.level_l == 0.0 && self.level_r == 0.0 && self.spectrum.iter().all(|&b| b == 0.0) {
            return;
        }
        self.level_l *= 0.78;
        self.level_r *= 0.78;
        if self.level_l < 0.0005 {
            self.level_l = 0.0;
        }
        if self.level_r < 0.0005 {
            self.level_r = 0.0;
        }
        for b in &mut self.spectrum {
            *b *= 0.80;
            if *b < 0.002 {
                *b = 0.0;
            }
        }
    }

    pub fn spectrum(&self) -> Vec<f32> {
        self.spectrum.to_vec()
    }

    pub fn levels(&self) -> (f32, f32) {
        (self.level_l, self.level_r)
    }

    fn recompute_spectrum(&mut self) {
        let mut re = [0.0_f32; FFT_SIZE];
        let mut im = [0.0_f32; FFT_SIZE];
        for (i, w) in self.hann_window.iter().enumerate() {
            let idx = (self.fft_pos + i) % FFT_SIZE;
            re[i] = self.fft_ring[idx] * *w;
        }
        fft_in_place(&mut re, &mut im);

        for (band, &(b0, b1)) in self.band_bins.iter().enumerate() {
            let mut sum = 0.0_f32;
            for bin in b0..b1 {
                let mag = (re[bin] * re[bin] + im[bin] * im[bin]).sqrt() / (FFT_SIZE as f32 * 0.25);
                sum += mag;
            }
            let avg = sum / (b1 - b0).max(1) as f32;
            let db = (20.0 * (avg + 1e-6).log10() + 56.0) / 56.0;
            let norm = db.clamp(0.0, 1.0);
            // Fast attack, smooth release.
            self.spectrum[band] = if norm > self.spectrum[band] {
                self.spectrum[band] * 0.3 + norm * 0.7
            } else {
                self.spectrum[band] * 0.78 + norm * 0.22
            };
        }
    }
}

/// Iterative radix-2 Cooley-Tukey FFT (power-of-two N).
fn fft_in_place(re: &mut [f32], im: &mut [f32]) {
    let n = re.len();
    let mut j = 0usize;
    for i in 1..n {
        let mut bit = n >> 1;
        while j & bit != 0 {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if i < j {
            re.swap(i, j);
            im.swap(i, j);
        }
    }

    let mut len = 2;
    while len <= n {
        let ang = -2.0 * PI / len as f32;
        let wlen_re = ang.cos();
        let wlen_im = ang.sin();
        let half = len / 2;
        for i in (0..n).step_by(len) {
            let mut w_re = 1.0_f32;
            let mut w_im = 0.0_f32;
            for k in 0..half {
                let u_re = re[i + k];
                let u_im = im[i + k];
                let v_re = re[i + k + half] * w_re - im[i + k + half] * w_im;
                let v_im = re[i + k + half] * w_im + im[i + k + half] * w_re;
                re[i + k] = u_re + v_re;
                im[i + k] = u_im + v_im;
                re[i + k + half] = u_re - v_re;
                im[i + k + half] = u_im - v_im;
                let next_re = w_re * wlen_re - w_im * wlen_im;
                w_im = w_re * wlen_im + w_im * wlen_re;
                w_re = next_re;
            }
        }
        len <<= 1;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn dsp_computes_spectrum_for_sine_wave() {
        let mut dsp = DspPipeline::new(48_000.0);
        let mut buf = vec![0.0_f32; 2048];
        for (i, frame) in buf.chunks_exact_mut(2).enumerate() {
            let s = (2.0 * PI * 1000.0 * i as f32 / 48_000.0).sin() * 0.5;
            frame[0] = s;
            frame[1] = s;
        }
        dsp.process_interleaved(&mut buf, 1.0, false, 0.0);
        let max_band = dsp.spectrum().into_iter().fold(0.0_f32, f32::max);
        assert!(max_band > 0.3, "expected non-trivial spectrum peak, got {max_band}");
        let (l, r) = dsp.levels();
        assert!(l > 0.3 && r > 0.3);
    }

    #[test]
    fn eq_boost_increases_energy_at_band() {
        let mut flat = DspPipeline::new(48_000.0);
        let mut boosted = DspPipeline::new(48_000.0);
        let mut settings = EqSettings::default();
        settings.bands_db[5] = 10.0; // 1 kHz
        boosted.update_eq(&settings);

        let make_sine = || {
            let mut buf = vec![0.0_f32; 4096];
            for (i, frame) in buf.chunks_exact_mut(2).enumerate() {
                let s = (2.0 * PI * 1000.0 * i as f32 / 48_000.0).sin() * 0.1;
                frame[0] = s;
                frame[1] = s;
            }
            buf
        };
        let mut b_flat = make_sine();
        let mut b_boost = make_sine();
        flat.process_interleaved(&mut b_flat, 1.0, false, 0.0);
        boosted.process_interleaved(&mut b_boost, 1.0, false, 0.0);
        let rms = |b: &[f32]| (b.iter().map(|x| x * x).sum::<f32>() / b.len() as f32).sqrt();
        assert!(rms(&b_boost) > rms(&b_flat) * 2.0);
    }
}
