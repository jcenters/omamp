use std::collections::VecDeque;
use std::io::Read;
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

use cpal::traits::{DeviceTrait, HostTrait, StreamTrait};

use crate::dsp::{DspPipeline, SPECTRUM_BANDS};
use crate::model::EqSettings;

pub const SAMPLE_RATE: u32 = 48_000;
const CHANNELS: usize = 2;
const RING_CAP_SAMPLES: usize = (SAMPLE_RATE as usize) * CHANNELS * 2; // 2 seconds stereo buffer

static PRIVATE_INPUTS: AtomicU64 = AtomicU64::new(0);
struct PrivateInputSlot<'a>(&'a AtomicU64);
impl Drop for PrivateInputSlot<'_> {
    fn drop(&mut self) { self.0.fetch_sub(1, Ordering::AcqRel); }
}

fn reserve_private_input(count: &AtomicU64, start_ms: u64) -> Result<PrivateInputSlot<'_>, String> {
    // Private inputs are non-seekable pipes; never silently download hours of audio to seek.
    if start_ms > 300_000 {
        return Err("This server stream supports seeking only within the first five minutes".into());
    }
    count.fetch_update(Ordering::AcqRel, Ordering::Acquire, |n| (n < 2).then_some(n + 1))
        .map_err(|_| "Previous server streams are still closing; try again shortly".to_string())?;
    Ok(PrivateInputSlot(count))
}

#[cfg(test)]
mod private_input_tests {
    use super::*;

    #[test]
    fn stalled_inputs_have_a_hard_limit_and_release_slots() {
        let count = AtomicU64::new(0);
        let first = reserve_private_input(&count, 0).unwrap();
        let second = reserve_private_input(&count, 300_000).unwrap();
        assert!(reserve_private_input(&count, 0).is_err());
        drop(first);
        assert!(reserve_private_input(&count, 300_001).is_err());
        assert!(reserve_private_input(&count, 0).is_ok());
        drop(second);
        assert_eq!(count.load(Ordering::Acquire), 0);
    }
}

struct SharedAudio {
    ring: VecDeque<f32>,
    eof: bool,
    playing: bool,
    volume: f32,
    muted: bool,
    balance: f32,
    dsp: DspPipeline,
    frames_played: u64,
    start_offset_ms: u64,
    track_ended: bool,
}

impl SharedAudio {
    fn new() -> Self {
        Self {
            ring: VecDeque::with_capacity(RING_CAP_SAMPLES),
            eof: false,
            playing: false,
            volume: 0.85,
            muted: false,
            balance: 0.0,
            dsp: DspPipeline::new(SAMPLE_RATE as f32),
            frames_played: 0,
            start_offset_ms: 0,
            track_ended: false,
        }
    }
}

struct ActiveChildren {
    feeder: Option<Child>,
    decoder: Option<Child>,
}

pub struct AudioEngine {
    shared: Arc<Mutex<SharedAudio>>,
    generation: Arc<AtomicU64>,
    children: Arc<Mutex<ActiveChildren>>,
    shutdown: Arc<AtomicBool>,
}

impl AudioEngine {
    pub fn new(enable_hardware_output: bool) -> Self {
        let shared = Arc::new(Mutex::new(SharedAudio::new()));
        let generation = Arc::new(AtomicU64::new(0));
        let children = Arc::new(Mutex::new(ActiveChildren {
            feeder: None,
            decoder: None,
        }));
        let shutdown = Arc::new(AtomicBool::new(false));

        let hw_started = if enable_hardware_output {
            let (tx, rx) = std::sync::mpsc::channel::<bool>();
            let shared_hw = shared.clone();
            let shutdown_hw = shutdown.clone();
            thread::spawn(move || {
                let stream = Self::try_start_cpal(shared_hw);
                let ok = stream.is_some();
                let _ = tx.send(ok);
                if ok {
                    while !shutdown_hw.load(Ordering::Relaxed) {
                        thread::sleep(Duration::from_millis(50));
                    }
                }
                drop(stream);
            });
            rx.recv_timeout(Duration::from_secs(2)).unwrap_or(false)
        } else {
            false
        };

        if !hw_started {
            let shared_bg = shared.clone();
            let shutdown_bg = shutdown.clone();
            thread::spawn(move || {
                let tick = Duration::from_millis(20);
                let chunk_samples = (SAMPLE_RATE as usize / 50) * CHANNELS;
                let mut scratch = vec![0.0_f32; chunk_samples];
                while !shutdown_bg.load(Ordering::Relaxed) {
                    let started = Instant::now();
                    {
                        let mut st = shared_bg.lock().unwrap();
                        if st.playing {
                            let avail = st.ring.len().min(chunk_samples);
                            if avail >= 2 {
                                let take = avail - (avail % 2);
                                for s in scratch.iter_mut().take(take) {
                                    *s = st.ring.pop_front().unwrap_or(0.0);
                                }
                                let (vol, muted, bal) = (st.volume, st.muted, st.balance);
                                st.dsp
                                    .process_interleaved(&mut scratch[..take], vol, muted, bal);
                                st.frames_played += (take / CHANNELS) as u64;
                            } else if st.eof {
                                st.playing = false;
                                st.track_ended = true;
                                st.dsp.decay_idle();
                            } else {
                                st.dsp.decay_idle();
                            }
                        } else {
                            st.dsp.decay_idle();
                        }
                    }
                    let elapsed = started.elapsed();
                    if elapsed < tick {
                        thread::sleep(tick - elapsed);
                    }
                }
            });
        }

        Self {
            shared,
            generation,
            children,
            shutdown,
        }
    }

    fn try_start_cpal(shared: Arc<Mutex<SharedAudio>>) -> Option<cpal::Stream> {
        let host = cpal::default_host();
        let device = host.default_output_device()?;
        let config = cpal::StreamConfig {
            channels: CHANNELS as u16,
            sample_rate: cpal::SampleRate(SAMPLE_RATE),
            buffer_size: cpal::BufferSize::Default,
        };
        let stream = device
            .build_output_stream(
                &config,
                move |data: &mut [f32], _: &cpal::OutputCallbackInfo| {
                    let Ok(mut st) = shared.try_lock() else {
                        data.fill(0.0);
                        return;
                    };
                    if !st.playing {
                        data.fill(0.0);
                        st.dsp.decay_idle();
                        return;
                    }
                    let mut filled = 0usize;
                    for sample in data.iter_mut() {
                        if let Some(v) = st.ring.pop_front() {
                            *sample = v;
                            filled += 1;
                        } else {
                            *sample = 0.0;
                        }
                    }
                    if filled >= 2 {
                        let even = filled - (filled % 2);
                        let (vol, muted, bal) = (st.volume, st.muted, st.balance);
                        st.dsp
                            .process_interleaved(&mut data[..even], vol, muted, bal);
                        st.frames_played += (even / CHANNELS) as u64;
                    } else if st.eof {
                        st.playing = false;
                        st.track_ended = true;
                        st.dsp.decay_idle();
                    }
                },
                |_err| {},
                None,
            )
            .ok()?;
        stream.play().ok()?;
        Some(stream)
    }

    /// Plays a local path, direct HTTP(S) URL, or `ytdlp://<target>` (piped through yt-dlp
    /// into ffmpeg so YouTube Music / SoundCloud streams never hit 403 Forbidden).
    pub fn play_source(&self, source: crate::services::PlaybackSource, start_ms: u64) -> Result<(), String> {
        // Open authenticated streams in-process. Neither ffmpeg argv nor public metadata sees credentials.
        let (source, private_input) = match source {
            crate::services::PlaybackSource::Public(s) => (s, None),
            crate::services::PlaybackSource::Provider(cfg, id) => {
                let slot = reserve_private_input(&PRIVATE_INPUTS, start_ms)?;
                (String::from("pipe:0"), Some((slot, crate::services::open_private_stream(&cfg, &id)?)))
            }
        };
        self.stop_decoder();
        let gen = self.generation.fetch_add(1, Ordering::SeqCst) + 1;

        {
            let mut st = self.shared.lock().unwrap();
            st.ring.clear();
            st.eof = false;
            st.playing = true;
            st.frames_played = 0;
            st.start_offset_ms = start_ms;
            st.track_ended = false;
            st.dsp.reset();
        }

        let ytdlp_spec: Option<(Option<&str>, &str)> = if let Some(rest) = source.strip_prefix("ytdlp+cookies://") {
            rest.split_once('|').map(|(b, u)| (Some(b), u))
        } else {
            source.strip_prefix("ytdlp://").map(|u| (None, u))
        };

        let (feeder_opt, mut decoder) = if let Some(rest) = source.strip_prefix("direct-http://") {
            let (hdr_b64, url) = rest
                .split_once('|')
                .ok_or_else(|| "Malformed direct-http stream ref".to_string())?;
            let hdr_bytes = base64::Engine::decode(&base64::engine::general_purpose::STANDARD, hdr_b64)
                .unwrap_or_default();
            let hdr_str = String::from_utf8_lossy(&hdr_bytes).to_string();

            let mut cmd = Command::new("ffmpeg");
            cmd.args([
                "-nostdin",
                "-v",
                "error",
                "-probesize",
                "32768",
                "-analyzeduration",
                "100000",
                "-fflags",
                "nobuffer",
                "-reconnect",
                "1",
                "-reconnect_streamed",
                "1",
                "-reconnect_delay_max",
                "3",
            ]);
            if !hdr_str.is_empty() {
                cmd.args(["-headers", &hdr_str]);
            }
            if start_ms > 0 {
                let secs = format!("{:.3}", start_ms as f64 / 1000.0);
                cmd.args(["-ss", &secs]);
            }
            cmd.args([
                "-i",
                url,
                "-vn",
                "-f",
                "f32le",
                "-acodec",
                "pcm_f32le",
                "-ar",
                &SAMPLE_RATE.to_string(),
                "-ac",
                "2",
                "pipe:1",
            ])
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::null());

            let dec = cmd
                .spawn()
                .map_err(|e| format!("Failed to start ffmpeg decoder: {e}"))?;
            (None, dec)
        } else if let Some((browser_opt, target)) = ytdlp_spec {
            let mut feeder = if let Some(browser) = browser_opt.filter(|b| !b.trim().is_empty()) {
                crate::services::ytm::spawn_scoped_stream(browser, target)?
            } else {
                Command::new("yt-dlp")
                    .args([
                        "--ignore-config",
                        "--no-cache-dir",
                        "-f",
                        "bestaudio[ext=webm]/bestaudio[ext=m4a]/bestaudio/best",
                        "--no-warnings",
                        "--no-playlist",
                        "-o",
                        "-",
                        target,
                    ])
                    .stdin(Stdio::null())
                    .stdout(Stdio::piped())
                    .stderr(Stdio::null())
                    .spawn()
                    .map_err(|e| format!("Failed to start yt-dlp stream: {e}"))?
            };
            let pipe_out = feeder
                .stdout
                .take()
                .ok_or_else(|| "Failed to attach yt-dlp stdout".to_string())?;

            let mut ff = Command::new("ffmpeg");
            ff.args([
                "-nostdin",
                "-v",
                "error",
                "-probesize",
                "32768",
                "-analyzeduration",
                "100000",
                "-fflags",
                "nobuffer",
                "-i",
                "pipe:0",
            ]);
            if start_ms > 0 {
                let secs = format!("{:.3}", start_ms as f64 / 1000.0);
                ff.args(["-ss", &secs]);
            }
            ff.args([
                "-vn",
                "-f",
                "f32le",
                "-acodec",
                "pcm_f32le",
                "-ar",
                &SAMPLE_RATE.to_string(),
                "-ac",
                "2",
                "pipe:1",
            ])
            .stdin(Stdio::from(pipe_out))
            .stdout(Stdio::piped())
            .stderr(Stdio::null());

            let dec = ff
                .spawn()
                .map_err(|e| format!("Failed to start ffmpeg decoder: {e}"))?;
            (Some(feeder), dec)
        } else {
            let mut cmd = Command::new("ffmpeg");
            cmd.args([
                "-nostdin",
                "-v",
                "error",
                "-probesize",
                "32768",
                "-analyzeduration",
                "100000",
                "-fflags",
                "nobuffer",
            ]);
            if start_ms > 0 && private_input.is_none() {
                let secs = format!("{:.3}", start_ms as f64 / 1000.0);
                cmd.args(["-ss", &secs]);
            }
            if source.starts_with("http://") || source.starts_with("https://") {
                cmd.args([
                    "-reconnect",
                    "1",
                    "-reconnect_streamed",
                    "1",
                    "-reconnect_delay_max",
                    "3",
                ]);
            }
            cmd.args(["-i", &source]);
            if start_ms > 0 && private_input.is_some() {
                // A pipe is not seekable; decode and discard up to the requested offset.
                cmd.args(["-ss", &format!("{:.3}", start_ms as f64 / 1000.0)]);
            }
            cmd.args([
                "-vn",
                "-f",
                "f32le",
                "-acodec",
                "pcm_f32le",
                "-ar",
                &SAMPLE_RATE.to_string(),
                "-ac",
                "2",
                "pipe:1",
            ])
            .stdin(if private_input.is_some() { Stdio::piped() } else { Stdio::null() })
            .stdout(Stdio::piped())
            .stderr(Stdio::null());

            let mut dec = cmd
                .spawn()
                .map_err(|e| format!("Failed to start ffmpeg decoder: {e}"))?;
            if let Some((slot, mut body)) = private_input {
                let mut stdin = dec.stdin.take().expect("piped provider input");
                let generation = self.generation.clone();
                std::thread::spawn(move || {
                    use std::io::Write;
                    let _slot = slot;
                    let mut buf = [0; 16 * 1024];
                    while generation.load(Ordering::Acquire) == gen {
                        match body.read(&mut buf) {
                            Ok(0) => break,
                            Ok(n) => {
                                if generation.load(Ordering::Acquire) != gen || stdin.write_all(&buf[..n]).is_err() { break; }
                            }
                            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
                            Err(_) => break,
                        }
                    }
                });
            }
            (None, dec)
        };

        let mut stdout = decoder
            .stdout
            .take()
            .ok_or_else(|| "Failed to attach ffmpeg stdout".to_string())?;
        {
            let mut slots = self.children.lock().unwrap();
            slots.feeder = feeder_opt;
            slots.decoder = Some(decoder);
        }

        let shared = self.shared.clone();
        let generation = self.generation.clone();
        let children = self.children.clone();

        thread::spawn(move || {
            let mut buf = [0u8; 8192];
            while generation.load(Ordering::SeqCst) == gen {
                loop {
                    if generation.load(Ordering::SeqCst) != gen {
                        return;
                    }
                    let (len, playing) = {
                        let st = shared.lock().unwrap();
                        (st.ring.len(), st.playing)
                    };
                    if len + 2048 < RING_CAP_SAMPLES {
                        break;
                    }
                    thread::sleep(Duration::from_millis(if playing { 40 } else { 100 }));
                }

                match stdout.read(&mut buf) {
                    Ok(0) => {
                        if generation.load(Ordering::SeqCst) == gen {
                            shared.lock().unwrap().eof = true;
                        }
                        break;
                    }
                    Ok(n) => {
                        if generation.load(Ordering::SeqCst) != gen {
                            break;
                        }
                        let mut st = shared.lock().unwrap();
                        for chunk in buf[..n].chunks_exact(4) {
                            let sample =
                                f32::from_le_bytes([chunk[0], chunk[1], chunk[2], chunk[3]]);
                            st.ring.push_back(sample);
                        }
                    }
                    Err(_) => {
                        if generation.load(Ordering::SeqCst) == gen {
                            shared.lock().unwrap().eof = true;
                        }
                        break;
                    }
                }
            }
            if generation.load(Ordering::SeqCst) == gen {
                let mut slots = children.lock().unwrap();
                if let Some(mut c) = slots.decoder.take() {
                    let _ = c.wait();
                }
                if let Some(mut f) = slots.feeder.take() {
                    let _ = f.wait();
                }
            }
        });

        Ok(())
    }

    pub fn set_playing(&self, playing: bool) {
        self.shared.lock().unwrap().playing = playing;
    }

    pub fn is_playing(&self) -> bool {
        self.shared.lock().unwrap().playing
    }

    pub fn stop(&self) {
        self.stop_decoder();
        let mut st = self.shared.lock().unwrap();
        st.playing = false;
        st.ring.clear();
        st.eof = true;
        st.frames_played = 0;
        st.start_offset_ms = 0;
        st.track_ended = false;
        st.dsp.reset();
    }

    pub fn position_ms(&self) -> u64 {
        let st = self.shared.lock().unwrap();
        st.start_offset_ms + (st.frames_played * 1000) / SAMPLE_RATE as u64
    }

    pub fn take_track_ended(&self) -> bool {
        let mut st = self.shared.lock().unwrap();
        let ended = st.track_ended;
        st.track_ended = false;
        ended
    }

    pub fn set_volume(&self, vol: f32) {
        self.shared.lock().unwrap().volume = vol.clamp(0.0, 1.5);
    }

    pub fn volume(&self) -> f32 {
        self.shared.lock().unwrap().volume
    }

    pub fn set_muted(&self, muted: bool) {
        self.shared.lock().unwrap().muted = muted;
    }

    pub fn muted(&self) -> bool {
        self.shared.lock().unwrap().muted
    }

    pub fn set_balance(&self, balance: f32) {
        self.shared.lock().unwrap().balance = balance.clamp(-1.0, 1.0);
    }

    pub fn balance(&self) -> f32 {
        self.shared.lock().unwrap().balance
    }

    pub fn update_eq(&self, eq: &EqSettings) {
        self.shared.lock().unwrap().dsp.update_eq(eq);
    }

    pub fn telemetry(&self) -> (Vec<f32>, f32, f32) {
        let st = self.shared.lock().unwrap();
        let (l, r) = st.dsp.levels();
        let spec = st.dsp.spectrum();
        if spec.len() == SPECTRUM_BANDS {
            (spec, l, r)
        } else {
            (vec![0.0; SPECTRUM_BANDS], l, r)
        }
    }

    fn stop_decoder(&self) {
        self.generation.fetch_add(1, Ordering::SeqCst);
        let mut slots = self.children.lock().unwrap();
        if let Some(mut c) = slots.decoder.take() {
            let _ = c.kill();
            let _ = c.wait();
        }
        if let Some(mut f) = slots.feeder.take() {
            let _ = f.kill();
            let _ = f.wait();
        }
    }
}

impl Drop for AudioEngine {
    fn drop(&mut self) {
        self.shutdown.store(true, Ordering::Relaxed);
        self.stop_decoder();
    }
}
