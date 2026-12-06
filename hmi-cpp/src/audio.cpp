#include "audio.hpp"

#include <algorithm>
#include <cmath>

#include "scenes.hpp"

namespace ksphmi {

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr double TAU = 2 * PI;

}  // namespace

// ------------------------------------------------------------------------------------------- shared clock

double waiting_sweep_angle(const std::string& skin, double now) {
    return (skin == "ksp1" || skin == "ksp2" || skin == "terminal" || skin == "bit8" || skin == "bit16" ? 1.0 : 1.2) * now;
}

bool waiting_lamp_lit(double now) { return std::fmod(now, 1.0) < .6; }

bool shows_waiting_screen(const Snapshot& s) {
    if (s.state == State::Flight) return false;
    if (s.state == State::NoVessel && ((s.scene == "vab" && s.ship) || find_view(s.scene))) return false;
    return true;
}

const char* sound_name(Sound s) {
    switch (s) {
        case Sound::RadarPing: return "radar ping";
        case Sound::LampClick: return "lamp click";
        case Sound::LinkAcquired: return "link acquired";
        case Sound::LinkLost: return "link lost";
        case Sound::Count: break;
    }
    return "?";
}

Category sound_category(Sound s) {
    switch (s) {
        case Sound::LinkLost: return Category::Alerts;
        case Sound::LinkAcquired: return Category::Events;
        default: return Category::Feedback;
    }
}

// ------------------------------------------------------------------------------------------- director

void AudioDirector::emit(AudioPlan& plan, Sound s, float gain, double now) {
    double& last = last_[size_t(s)];
    if (now - last < RATE_LIMIT) return;
    last = now;
    plan.cues.push_back({s, gain});
}

AudioPlan AudioDirector::update(const AudioFrame& f) {
    AudioPlan plan;
    plan.hum = ambient ? 1.0f : 0.0f;
    const long long turn = static_cast<long long>(std::floor(waiting_sweep_angle(f.skin, f.now) / TAU));
    const long long second = static_cast<long long>(std::floor(f.now));
    if (started_) {
        // Acquired on entering flight; lost only when the link is really gone (back to Connecting): leaving flight
        // for the Space Center or an editor keeps the link up and makes no link cue (mac-claude review of 37f7af6).
        if (f.state == State::Flight && state_ != State::Flight) emit(plan, Sound::LinkAcquired, 1, f.now);
        else if (f.state == State::Connecting && state_ != State::Connecting) emit(plan, Sound::LinkLost, 1, f.now);
        // Only while the same radar stays on screen: a new skin turns at another rate (a jump in turns) and a
        // screen that just appeared starts its sweep silently.
        if (f.waiting_screen && waiting_ && f.skin == skin_) {
            if (turn > sweep_turn_) emit(plan, Sound::RadarPing, f.state == State::NoVessel ? SOFT_PING : 1, f.now);
            if (f.state == State::Connecting && state_ == State::Connecting && second > lamp_second_)
                emit(plan, Sound::LampClick, 1, f.now);
        }
    }
    started_ = true;
    state_ = f.state;
    waiting_ = f.waiting_screen;
    skin_ = f.skin;
    sweep_turn_ = turn;
    lamp_second_ = second;
    return plan;
}

// ------------------------------------------------------------------------------------------- synthesis
//
// Apollo spacecraft / Mission Control genre for every skin (user, 2026-11-21: phase 1's blips sounded like a
// cheap video game). Everything is physically inspired synthesis, no recordings: seeded noise for static, hiss,
// fans and pumps; resonant band-pass filters for the relay and the sonar return; an S-band voice-loop channel
// (300-3400 Hz band after a soft saturation) for the Quindar tones; a small Schroeder cabin reverb. The Quindar
// tones themselves are pure sines by definition (2525 / 2475 Hz, 250 ms); their texture comes from the channel.

namespace {

/// xorshift32: the same noise on every platform and every run.
struct Noise {
    uint32_t s;
    explicit Noise(uint32_t seed) : s(seed ? seed : 1) {}
    double operator()() {  // uniform in [-1, 1)
        s ^= s << 13, s ^= s >> 17, s ^= s << 5;
        return s / 2147483648.0 - 1;
    }
};

/// RBJ cookbook biquad (direct form I, double precision).
struct Biquad {
    enum Type { LowPass, HighPass, BandPass };
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    Biquad() = default;
    Biquad(Type type, double f, double q, int rate) {
        const double w = TAU * f / rate, c = std::cos(w), alpha = std::sin(w) / (2 * q), a0 = 1 + alpha;
        switch (type) {
            case LowPass: b0 = b2 = (1 - c) / 2, b1 = 1 - c; break;
            case HighPass: b0 = b2 = (1 + c) / 2, b1 = -(1 + c); break;
            case BandPass: b0 = alpha, b1 = 0, b2 = -alpha; break;  // 0 dB at the centre
        }
        b0 /= a0, b1 /= a0, b2 /= a0, a1 = -2 * c / a0, a2 = (1 - alpha) / a0;
    }
    double operator()(double x) {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1, x1 = x, y2 = y1, y1 = y;
        return y;
    }
};

/// The S-band voice loop's audio band: two high-pass and two low-pass sections.
struct Channel {
    Biquad hp1, hp2, lp1, lp2;
    Channel(double lo, double hi, int rate)
        : hp1(Biquad::HighPass, lo, 0.707, rate), hp2(Biquad::HighPass, lo, 0.707, rate),
          lp1(Biquad::LowPass, hi, 0.707, rate), lp2(Biquad::LowPass, hi, 0.707, rate) {}
    double operator()(double x) { return lp2(lp1(hp2(hp1(x)))); }
};

/// Band-limited radio static (about unit RMS) with sparse crackle and a slow flutter.
struct Static {
    Noise n;
    Channel band;
    int rate;
    long long i = 0;
    Static(uint32_t seed, int rate) : n(seed), band(300, 3000, rate), rate(rate) {}
    double operator()() {
        double x = n();
        if (n() > 0.9993) x += 9 * n();  // a crackle now and then
        const double t = double(i++) / rate, flutter = 1 + 0.18 * std::sin(TAU * 7.3 * t) + 0.1 * std::sin(TAU * 13.1 * t);
        return 4.5 * band(x) * flutter;
    }
};

double soft_clip(double x, double drive) { return std::tanh(drive * x) / drive; }

double fade(double t, double attack) { return attack <= 0 ? 1.0 : std::min(1.0, std::max(0.0, t / attack)); }

void normalize_peak(std::vector<float>& x, double peak) {
    float m = 0;
    for (float v : x) m = std::max(m, std::fabs(v));
    if (m > 0)
        for (float& v : x) v = float(v * peak / m);
}

/// A small cabin (a few metres, hard panels): four damped combs and two all-passes, `wet` added to the dry
/// signal. The output is `tail` seconds longer than the input.
std::vector<float> cabin(const std::vector<float>& dry, double wet, double tail, int rate) {
    std::vector<float> out(dry.size() + size_t(tail * rate), 0.0f);
    std::copy(dry.begin(), dry.end(), out.begin());
    std::vector<double> rev(out.size(), 0.0);
    for (double ms : {23.3, 28.9, 33.7, 39.1}) {
        const size_t d = size_t(ms * rate / 1000);
        std::vector<double> y(out.size(), 0.0);
        double damp = 0;
        for (size_t i = 0; i < out.size(); ++i) {
            const double x = i < dry.size() ? dry[i] : 0.0, back = i >= d ? y[i - d] : 0.0;
            damp = 0.6 * back + 0.4 * damp;  // panels absorb the highs
            y[i] = x + 0.55 * damp;
            rev[i] += 0.25 * y[i];
        }
    }
    for (double ms : {5.0, 1.7}) {
        const size_t d = size_t(ms * rate / 1000);
        std::vector<double> in = rev;
        for (size_t i = 0; i < rev.size(); ++i) {
            const double delayed_in = i >= d ? in[i - d] : 0.0, delayed_out = i >= d ? rev[i - d] : 0.0;
            rev[i] = -0.5 * in[i] + delayed_in + 0.5 * delayed_out;
        }
    }
    for (size_t i = 0; i < out.size(); ++i) out[i] += float(wet * rev[i]);
    return out;
}

std::vector<float> zeros(double seconds, int rate) { return std::vector<float>(size_t(seconds * rate), 0.0f); }

/// Quindar tone (250 ms, 4 ms ramps) at `amp`, starting at `start` seconds, or 0.
double quindar(double t, double start, double hz, double amp) {
    const double u = t - start;
    if (u < 0 || u >= 0.25) return 0;
    return amp * std::min({1.0, u / 0.004, (0.25 - u) / 0.004}) * std::sin(TAU * hz * u);
}

std::vector<float> link_acquired(int rate) {
    // Squelch opens on the carrier: a burst of loop static that settles to a low hiss, the 2525 Hz intro tone
    // over it, then the hiss closes softly.
    auto out = zeros(1.25, rate);
    Static stat(0x51A7C0DEu, rate);
    Channel loop(300, 3400, rate);
    for (size_t i = 0; i < out.size(); ++i) {
        const double t = double(i) / rate;
        const double squelch = (1 - std::exp(-t / 0.018)) * (0.22 + 0.78 * std::exp(-t / 0.11)) * std::min(1.0, (1.25 - t) / 0.35);
        const double x = 0.2 * squelch * stat() + quindar(t, 0.09, 2525, 0.5);
        out[i] = float(loop(soft_clip(x, 1.8)));
    }
    out = cabin(out, 0.12, 0.3, rate);
    normalize_peak(out, 0.5);
    return out;
}

std::vector<float> link_lost(int rate) {
    // The 2475 Hz release tone over a faint hiss, then the carrier drops: static that decays, and the squelch
    // tail (a short wide burst cut off sharply).
    auto out = zeros(1.0, rate);
    Static stat(0x10575EEDu, rate);
    Noise tail_noise(0x7A11u);
    Channel loop(300, 3400, rate), wide(250, 5000, rate);
    for (size_t i = 0; i < out.size(); ++i) {
        const double t = double(i) / rate;
        const double hiss = t < 0.25 ? 0.04 : 0.04 + 0.2 * fade(t - 0.25, 0.012) * std::exp(-(t - 0.25) / 0.22);
        double x = hiss * stat() + quindar(t, 0, 2475, 0.5);
        if (t >= 0.80 && t < 0.905) x += 0.32 * fade(t - 0.80, 0.004) * std::min(1.0, (0.905 - t) / 0.003) * wide(tail_noise());
        else wide(0);
        out[i] = float(loop(soft_clip(x, 1.8)));
    }
    out = cabin(out, 0.12, 0.3, rate);
    normalize_peak(out, 0.55);
    return out;
}

std::vector<float> radar_ping(int rate) {
    // One sonar/radar return: a noise-excited narrow resonance plus a slightly falling carrier (a hint of
    // Doppler) with amplitude jitter, two darker echoes, a faint receiver hiss bed, all in the cabin.
    const double hz = 1180;
    auto ret = zeros(0.6, rate);
    {
        Noise n(0x0B1E55u);
        Biquad r1(Biquad::BandPass, hz, 140, rate), r2(Biquad::BandPass, hz, 140, rate), jitter(Biquad::LowPass, 40, 0.7, rate);
        std::vector<double> ring(ret.size());
        double ring_peak = 1e-12, phase = 0;
        for (size_t i = 0; i < ret.size(); ++i) {
            const double t = double(i) / rate, excite = n() * fade(t, 0.004) * std::exp(-t / 0.03);
            ring[i] = r2(r1(excite)), ring_peak = std::max(ring_peak, std::fabs(ring[i]));
        }
        for (size_t i = 0; i < ret.size(); ++i) {
            const double t = double(i) / rate, f = hz - 30 * std::min(1.0, t / 0.4);
            phase += TAU * f / rate;
            const double env = fade(t, 0.008) * std::exp(-t / 0.085), wobble = 1 + 0.35 * 30 * jitter(n());
            ret[i] = float(0.55 * ring[i] / ring_peak + 0.45 * env * wobble * std::sin(phase));
        }
    }
    auto out = zeros(1.3, rate);
    Biquad dark1(Biquad::LowPass, 1500, 0.7, rate), dark2a(Biquad::LowPass, 1200, 0.7, rate), dark2b(Biquad::LowPass, 1200, 0.7, rate);
    Static hiss(0x415Eu, rate);
    const size_t e1 = size_t(0.31 * rate), e2 = size_t(0.62 * rate);
    for (size_t i = 0; i < out.size(); ++i) {
        const double t = double(i) / rate;
        const double direct = i < ret.size() ? ret[i] : 0.0;
        const double echo1 = i >= e1 && i - e1 < ret.size() ? ret[i - e1] : 0.0;
        const double echo2 = i >= e2 && i - e2 < ret.size() ? ret[i - e2] : 0.0;
        const double bed = 0.022 * fade(t, 0.03) * std::exp(-t / 0.6) * hiss();
        out[i] = float(direct + 0.32 * dark1(echo1) + 0.12 * dark2b(dark2a(echo2)) + bed);
    }
    out = cabin(out, 0.2, 0.3, rate);
    normalize_peak(out, 0.4);
    return out;
}

std::vector<float> lamp_click(int rate) {
    // A small annunciator relay: the armature's strike and one bounce, ringing the contact spring (2.9 and
    // 5.2 kHz) and the housing (900 Hz).
    auto dry = zeros(0.06, rate);
    Noise n(0x2545F491u);
    Biquad spring(Biquad::BandPass, 2900, 14, rate), overtone(Biquad::BandPass, 5200, 10, rate),
        housing(Biquad::BandPass, 900, 5, rate), edge(Biquad::HighPass, 1000, 0.7, rate);
    for (size_t i = 0; i < dry.size(); ++i) {
        const double t = double(i) / rate;
        double x = n() * std::exp(-t / 0.0008);
        if (t >= 0.007) x += 0.45 * n() * std::exp(-(t - 0.007) / 0.0006);
        dry[i] = float(spring(x) + 0.5 * overtone(x) + 0.6 * housing(x) + 0.3 * edge(x));
    }
    auto out = cabin(dry, 0.1, 0.2, rate);
    normalize_peak(out, 0.16);
    return out;
}

}  // namespace

std::vector<float> synthesize(Sound s, int rate) {
    std::vector<float> out;
    switch (s) {
        case Sound::RadarPing: out = radar_ping(rate); break;
        case Sound::LampClick: out = lamp_click(rate); break;
        case Sound::LinkAcquired: out = link_acquired(rate); break;
        case Sound::LinkLost: out = link_lost(rate); break;
        case Sound::Count: break;
    }
    const size_t ramp = std::min(out.size(), size_t(rate / 200));  // 5 ms to zero: no click at the end
    for (size_t i = 0; i < ramp; ++i) out[out.size() - 1 - i] *= float(i) / ramp;
    return out;
}

std::vector<float> synthesize_ambient(int rate) {
    const size_t n = size_t(AMBIENT_LOOP_SECONDS) * rate, xfade = size_t(rate / 2);
    // 1. the noise bed, AMBIENT_LOOP_SECONDS + 0.5 s, its end cross-faded (equal power) onto its start
    std::vector<double> fan(n + xfade), pumps(n + xfade);
    {
        Noise w(0xEC5F00Du);
        double p0 = 0, p1 = 0, p2 = 0, brown = 0;
        Biquad fan_lp(Biquad::LowPass, 1800, 0.6, rate), fan_hp(Biquad::HighPass, 70, 0.7, rate);
        Biquad blade(Biquad::BandPass, 182, 18, rate), pump_lp(Biquad::LowPass, 260, 0.7, rate);
        Biquad sizzle(Biquad::BandPass, 400, 40, rate);
        for (size_t i = 0; i < fan.size(); ++i) {
            const double x = w();
            p0 = 0.99765 * p0 + x * 0.0990460, p1 = 0.96300 * p1 + x * 0.2965164, p2 = 0.57000 * p2 + x * 1.0526913;
            const double pink = 0.25 * (p0 + p1 + p2 + x * 0.1848);
            brown = (brown + 0.02 * w()) / 1.02;
            // fans: pink noise with a blade-pass tone made of noise; pumps: brown noise; 400 Hz bus sizzle
            fan[i] = 0.11 * fan_hp(fan_lp(pink)) + 0.05 * blade(x) + 0.012 * sizzle(x);
            pumps[i] = 0.9 * pump_lp(3.5 * brown);
        }
        for (size_t i = 0; i < xfade; ++i) {
            const double a = double(i) / xfade * TAU / 4;
            fan[i] = fan[i] * std::sin(a) + fan[n + i] * std::cos(a);
            pumps[i] = pumps[i] * std::sin(a) + pumps[n + i] * std::cos(a);
        }
    }
    // 2. periodic parts: every frequency is a whole number of cycles per loop, so the seam is invisible
    const double L = AMBIENT_LOOP_SECONDS;
    auto slow = [&](double t, int k1, int k2, double ph) {  // a slow "random" wander in about -1..1
        return 0.6 * std::sin(TAU * k1 / L * t + ph) + 0.4 * std::sin(TAU * k2 / L * t + 2.1 * ph);
    };
    std::vector<float> out(n);
    for (size_t i = 0; i < n; ++i) {
        const double t = double(i) / rate;
        const double fans = 1 + 0.12 * slow(t, 3, 7, 0.4);                      // airflow breathes
        const double pump = 1 + 0.22 * std::sin(TAU * 69 / L * t) * (1 + 0.3 * slow(t, 2, 5, 1.3));  // ~4.3 Hz strokes
        double hum = 0;
        const double harmonics[][2] = {{1, 1.0}, {2, 0.32}, {3, 0.22}, {5, 0.1}, {7, 0.05}};
        for (int h = 0; h < 5; ++h)
            hum += harmonics[h][1] * (1 + 0.25 * slow(t, 4 + h, 9 + 2 * h, 0.7 * h)) *
                   std::sin(TAU * 400 * harmonics[h][0] * t + h);
        hum = 0.018 * soft_clip(hum, 1.4) * (1 + 0.1 * slow(t, 1, 6, 2.0));
        out[i] = float(fan[i] * fans + pumps[i] * pump + hum);
    }
    // a fixed level: about -24 dBFS RMS before the master and ambient gains
    double sum = 0;
    for (float v : out) sum += double(v) * v;
    const double rms = std::sqrt(sum / n), k = rms > 0 ? 0.063 / rms : 0;
    for (float& v : out) v = float(v * k);
    return out;
}

// ------------------------------------------------------------------------------------------- mixer

Mixer::Mixer(int rate) : rate_(rate) {
    for (size_t i = 0; i < pcm_.size(); ++i) pcm_[i] = synthesize(Sound(i), rate);
    ambient_ = synthesize_ambient(rate);
    set_gains(AudioGains{});
}

bool Mixer::play(const Cue& c) {
    if (c.sound >= Sound::Count) return false;
    const size_t head = head_.load(std::memory_order_relaxed);
    if (head - tail_.load(std::memory_order_acquire) >= QUEUE) return false;
    queue_[head % QUEUE] = c;
    head_.store(head + 1, std::memory_order_release);
    return true;
}

void Mixer::set_gains(const AudioGains& g) {
    volume_.store(g.volume);
    for (size_t i = 0; i < category_.size(); ++i) category_[i].store(g.category[i]);
}

void Mixer::mix(int16_t* out, int frames, int channels) {
    // new cues: a free voice, else the one nearest its end is replaced
    for (size_t tail = tail_.load(std::memory_order_relaxed); tail != head_.load(std::memory_order_acquire);) {
        const Cue c = queue_[tail % QUEUE];
        tail_.store(++tail, std::memory_order_release);
        Voice* v = &voices_[0];
        for (Voice& candidate : voices_) {
            if (!candidate.pcm) { v = &candidate; break; }
            if (v->pcm && candidate.pos * v->pcm->size() > v->pos * candidate.pcm->size()) v = &candidate;
        }
        *v = Voice{&pcm_[size_t(c.sound)], 0, c.gain, sound_category(c.sound)};
    }
    const float volume = volume_.load(), hum_target = hum_target_.load();
    const bool muted = muted_.load();
    std::array<float, size_t(Category::Count)> cat;
    for (size_t i = 0; i < cat.size(); ++i) cat[i] = category_[i].load();
    const float ambient = cat[size_t(Category::Ambient)];
    const float smooth = 1.0f / (0.05f * rate_);  // the ambience fades in or out over ~50 ms
    int active = 0;
    for (int f = 0; f < frames; ++f) {
        float x = 0;
        for (Voice& v : voices_) {
            if (!v.pcm) continue;
            x += (*v.pcm)[v.pos] * v.gain * cat[size_t(v.category)];
            if (++v.pos >= v.pcm->size()) v.pcm = nullptr;
        }
        hum_level_ += (hum_target - hum_level_) * smooth;
        if (hum_level_ > 1e-5f) x += hum_level_ * ambient * ambient_[ambient_pos_];  // the precomputed cabin loop
        if (++ambient_pos_ >= ambient_.size()) ambient_pos_ = 0;
        x = muted ? 0.0f : std::clamp(x * volume, -1.0f, 1.0f);
        const int16_t sample = static_cast<int16_t>(std::lround(x * 32767.0f));
        for (int ch = 0; ch < channels; ++ch) out[f * channels + ch] = sample;
    }
    for (const Voice& v : voices_) active += v.pcm != nullptr;
    active_.store(active);
}

// ------------------------------------------------------------------------------------------- WAV and dumps

std::vector<uint8_t> wav_header(int rate, int channels, uint32_t data_bytes) {
    std::vector<uint8_t> h;
    auto text = [&](const char* s) { h.insert(h.end(), s, s + 4); };
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) h.push_back(uint8_t(v >> (8 * i))); };
    auto u16 = [&](uint16_t v) { h.push_back(uint8_t(v)), h.push_back(uint8_t(v >> 8)); };
    text("RIFF");
    u32(36 + data_bytes);
    text("WAVE");
    text("fmt ");
    u32(16);
    u16(1);  // PCM
    u16(uint16_t(channels));
    u32(uint32_t(rate));
    u32(uint32_t(rate * channels * 2));
    u16(uint16_t(channels * 2));
    u16(16);
    text("data");
    u32(data_bytes);
    return h;
}

bool write_wav(const std::string& path, int rate, int channels, const std::vector<int16_t>& samples) {
    WavWriter w;
    if (!w.open(path, rate, channels)) return false;
    const bool ok = samples.empty() || w.append(samples.data(), samples.size());
    w.close();
    return ok;
}

bool WavWriter::open(const std::string& path, int rate, int channels) {
    close();
    f_ = std::fopen(path.c_str(), "wb");
    if (!f_) return false;
    rate_ = rate, channels_ = channels, bytes_ = 0;
    const auto h = wav_header(rate, channels, 0);
    if (std::fwrite(h.data(), 1, h.size(), f_) != h.size()) return close(), false;
    return true;
}

bool WavWriter::append(const int16_t* samples, size_t count) {
    if (!f_) return false;
    if (std::fwrite(samples, sizeof(int16_t), count, f_) != count) return false;  // little-endian hosts only
    bytes_ += uint32_t(count * sizeof(int16_t));
    const auto h = wav_header(rate_, channels_, bytes_);
    if (std::fseek(f_, 0, SEEK_SET) != 0 || std::fwrite(h.data(), 1, h.size(), f_) != h.size() ||
        std::fseek(f_, 0, SEEK_END) != 0)
        return false;
    return std::fflush(f_) == 0;
}

void WavWriter::close() {
    if (f_) std::fclose(f_);
    f_ = nullptr;
}

SampleRing::SampleRing(size_t capacity, size_t chunk) : buf_(std::max<size_t>(capacity, 1)), chunk_(std::max<size_t>(chunk, 1)) {}

void SampleRing::write(const int16_t* samples, size_t count) {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t cap = buf_.size();
    if (count > cap) samples += count - cap, total_ += count - cap, count = cap;
    size_t at = size_t(total_ % cap);
    const size_t first = std::min(count, cap - at);
    std::copy(samples, samples + first, buf_.begin() + at);
    std::copy(samples + first, samples + count, buf_.begin());
    total_ += count;
}

std::vector<int16_t> SampleRing::snapshot() const {
    uint64_t from = 0;
    return since(from);
}

std::vector<int16_t> SampleRing::since(uint64_t& from, uint64_t* lost) const {
    // The audio callback writes under the same mutex, so it is held for one chunk at a time (a few
    // microseconds), never for the whole 60 s copy: a SIGUSR2 dump must not make the device underrun.
    const uint64_t cap = buf_.size();
    uint64_t skipped = 0, end;
    std::vector<int16_t> out;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        end = total_;
        if (from > end) from = end;
        if (end - from > cap) skipped += end - from - cap, from = end - cap;
        out.reserve(size_t(end - from));
    }
    while (from < end) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (total_ - from > cap) {  // overwritten by the writer while we copied the chunks before it
            const uint64_t oldest = std::min(end, total_ - cap);
            skipped += oldest - from, from = oldest;
            if (from >= end) break;
        }
        const size_t at = size_t(from % cap);
        const size_t n = size_t(std::min<uint64_t>({end - from, chunk_, cap - at}));
        out.insert(out.end(), buf_.begin() + at, buf_.begin() + at + n);
        from += n;
    }
    if (lost) *lost = skipped;
    return out;
}

uint64_t SampleRing::total() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return total_;
}

}  // namespace ksphmi
