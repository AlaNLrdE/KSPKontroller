// Offline audio previews (docs/hmi.rst "Audio"): every cue as synthesized (dry, unity gain), one ambient loop, and
// a 30 s TELEMETRY LINK scene through the real AudioDirector and Mixer at the default [audio] gains, as 48 kHz
// mono 16-bit WAV files in DIR. Prints peak, RMS and loudest-400-ms RMS per file; exits 1 if any file reaches
// -1 dBFS or clips. No SDL, no device: listen to the files anywhere (./ci hmi_audio_previews).
//
//   ksphmi_audio_preview DIR
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "audio.hpp"

using namespace ksphmi;

namespace {

std::vector<int16_t> to_pcm16(const std::vector<float>& x) {
    std::vector<int16_t> out(x.size());
    for (size_t i = 0; i < x.size(); ++i) out[i] = int16_t(std::lround(std::clamp(x[i], -1.0f, 1.0f) * 32767.0f));
    return out;
}

double db(double v) { return v > 0 ? 20 * std::log10(v) : -200; }

/// The scene: 13 s of link search on the ksp1 waiting screen (pings, lamp clicks, cabin bed), the link comes up
/// (flight, 8 s), then drops (link search again until 30 s). 30 frames a second, as the HMI draws.
std::vector<int16_t> scene(double seconds) {
    AudioDirector director;
    Mixer mixer;  // default gains: volume 0.6, alerts 1, feedback 0.8, events 0.7, ambient 0.5
    std::vector<int16_t> out(size_t(seconds * AUDIO_RATE));
    const double start = 1000.25, fps = 30;
    size_t done = 0;
    for (int frame = 0; done < out.size(); ++frame) {
        const double t = frame / fps;
        const State st = t < 13 ? State::Connecting : t < 21 ? State::Flight : State::Connecting;
        const AudioPlan plan = director.update({st, "ksp1", st != State::Flight, start + t});
        for (const Cue& c : plan.cues) mixer.play(c);
        mixer.set_hum(plan.hum);
        const size_t until = std::min(out.size(), size_t((frame + 1) / fps * AUDIO_RATE));
        if (until > done) mixer.mix(out.data() + done, int(until - done), 1);
        done = std::max(done, until);
    }
    return out;
}

bool report(const std::string& dir, const std::string& name, const std::vector<int16_t>& pcm) {
    const std::string path = dir + "/" + name + ".wav";
    if (!write_wav(path, AUDIO_RATE, 1, pcm)) {
        std::fprintf(stderr, "cannot write %s\n", path.c_str());
        return false;
    }
    double peak = 0, sum = 0, loudest = 0;
    size_t clipped = 0;
    const size_t win = AUDIO_RATE * 2 / 5;
    double wsum = 0;
    for (size_t i = 0; i < pcm.size(); ++i) {
        const double x = pcm[i] / 32768.0;
        peak = std::max(peak, std::fabs(x)), sum += x * x, wsum += x * x;
        clipped += pcm[i] >= 32767 || pcm[i] <= -32767;
        if (i >= win) wsum -= (pcm[i - win] / 32768.0) * (pcm[i - win] / 32768.0);
        if (i + 1 >= std::min(win, pcm.size())) loudest = std::max(loudest, wsum / double(std::min(win, pcm.size())));
    }
    const double rms = std::sqrt(sum / std::max<size_t>(pcm.size(), 1));
    const bool ok = db(peak) < -1 && clipped == 0;
    std::printf("%-22s %6.2f s  peak %6.1f dBFS  rms %6.1f dBFS  loudest 400 ms %6.1f dBFS  clipped %zu%s\n",
                name.c_str(), pcm.size() / double(AUDIO_RATE), db(peak), db(rms), db(std::sqrt(loudest)), clipped,
                ok ? "" : "  FAIL");
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s DIR\n", argv[0]);
        return 2;
    }
    const std::string dir = argv[1];
    bool ok = true;
    const struct { Sound sound; const char* file; } cues[] = {{Sound::RadarPing, "radar-ping"},
                                                             {Sound::LampClick, "lamp-click"},
                                                             {Sound::LinkAcquired, "link-acquired"},
                                                             {Sound::LinkLost, "link-lost"}};
    for (const auto& c : cues) ok = report(dir, c.file, to_pcm16(synthesize(c.sound))) && ok;
    ok = report(dir, "ambient-loop", to_pcm16(synthesize_ambient())) && ok;
    ok = report(dir, "telemetry-link-scene", scene(30)) && ok;
    return ok ? 0 : 1;
}
