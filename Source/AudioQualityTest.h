#pragma once
// --audio-quality-test [--only b1,b2,c] [--out <dir>] [--jobs N] [--quick] [--speech <wav>]
//
// Numerical audio-quality battery. NOTHING is played: no audio device is opened. The engine is called
// directly (like a device would, paced in real time where plugins run helper threads), the "room" is
// a convolution in memory and results are numbers + WAV/PNG files in a folder OUTSIDE the repo
// (default ~/Documents/StageRack Reports/audio-quality/<date>/).
// Speech: --speech <wav> (or STAGERACK_AQ_SPEECH) = a long recording of a voice, read only; without it a synthetic voice is used.
//
//   b1  null test: rack with every plugin bypassed must return the input bit for bit, latency 0
//   b2  continuity: click / level-step / gap / NaN / denormal detector on the outputs while racks are
//       duplicated and deleted, plugins bypassed, scenes recalled, plugins replaced, mute, fader
//   c   feedback loop mic -> rack (De-Feedback) -> "loudspeaker" -> synthetic room -> mic: gain at which
//       the loop rings with and without De-Feedback (VST3 and AU), reaction to a whistle and to a gain
//       step, speech artefacts, De-Feedback inside StageRack vs the same plugin alone in a bare host,
//       two mics in parallel, two instances in series, short and long room
//
// The C trials run in CHILD processes of this executable (--aq-worker key=value ...): plugins are
// never destroyed (a worker leaves with _Exit), a crash only loses one trial, several run at once.
// The command line of one trial is printed with its result, so it can be repeated by hand.
#include <JuceHeader.h>
#include "Engine/Session.h"
#include "Plugins/PluginManager.h"
#include "Engine/Features.h"
#include <map>
#include <complex>
#include <CoreFoundation/CoreFoundation.h>
#include <thread>
#include <iostream>

namespace stagerack::aq
{
constexpr double kSr = 48000.0;
static const char* kVst3 = "/Library/Audio/Plug-Ins/VST3/Defeedback.vst3";
static const char* kAu   = "/Library/Audio/Plug-Ins/Components/Defeedback.component";
inline juce::String& speechPath() { static juce::String p; return p; }   // --speech <wav> or STAGERACK_AQ_SPEECH: any long speech recording (read only, never copied); empty = synthetic voice

/** Small radix-2 FFT (juce_dsp is not part of this build). Real transforms use JUCE's layout: bins 0..N/2 as re, im pairs. */
struct Fft
{
    explicit Fft (int order) : n (1 << order), rev ((size_t) (1 << order)), tw ((size_t) (1 << order) / 2), scratch ((size_t) (1 << order))
    {
        for (int i = 0; i < n; ++i) { int r = 0; for (int b = 0; b < order; ++b) if (i & (1 << b)) r |= 1 << (order - 1 - b); rev[(size_t) i] = r; }
        for (int i = 0; i < n / 2; ++i) tw[(size_t) i] = std::polar (1.0, -juce::MathConstants<double>::twoPi * i / n);
    }
    void run (bool inverse) const
    {
        auto& a = scratch;
        for (int i = 0; i < n; ++i) if (rev[(size_t) i] > i) std::swap (a[(size_t) i], a[(size_t) rev[(size_t) i]]);
        for (int len = 2; len <= n; len <<= 1)
            for (int i = 0; i < n; i += len)
                for (int k = 0; k < len / 2; ++k)
                {
                    auto w = tw[(size_t) (k * (n / len))]; if (inverse) w = std::conj (w);
                    const auto u = a[(size_t) (i + k)], v = a[(size_t) (i + k + len / 2)] * w;
                    a[(size_t) (i + k)] = u + v; a[(size_t) (i + k + len / 2)] = u - v;
                }
    }
    void performRealOnlyForwardTransform (float* d, bool = true) const
    {
        for (int i = 0; i < n; ++i) scratch[(size_t) i] = d[i];
        run (false);
        for (int k = 0; k <= n / 2; ++k) { d[2 * k] = (float) scratch[(size_t) k].real(); d[2 * k + 1] = (float) scratch[(size_t) k].imag(); }
    }
    void performRealOnlyInverseTransform (float* d) const
    {
        for (int k = 0; k <= n / 2; ++k) scratch[(size_t) k] = { d[2 * k], d[2 * k + 1] };
        for (int k = 1; k < n / 2; ++k) scratch[(size_t) (n - k)] = std::conj (scratch[(size_t) k]);
        run (true);
        for (int i = 0; i < n; ++i) d[i] = (float) (scratch[(size_t) i].real() / n);
    }
    int n;
    std::vector<int> rev;
    std::vector<std::complex<double>> tw;
    mutable std::vector<std::complex<double>> scratch;
};

inline double toDb (double x) { return 20.0 * std::log10 (std::max (x, 1.0e-12)); }

//==============================================================================
// signals and files
inline double rmsOf (const std::vector<float>& v, size_t a = 0, size_t b = (size_t) -1)
{
    b = std::min (b, v.size());
    if (a >= b) return 0.0;
    double s = 0.0;
    for (size_t i = a; i < b; ++i) s += (double) v[i] * v[i];
    return std::sqrt (s / (double) (b - a));
}

inline void writeWav (const juce::File& f, const std::vector<std::vector<float>>& ch)
{
    if (ch.empty() || ch[0].empty()) return;
    f.getParentDirectory().createDirectory();
    f.deleteFile();
    juce::WavAudioFormat wav;
    auto* os = new juce::FileOutputStream (f);
    if (os->failedToOpen()) { delete os; return; }
    std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (os, kSr, (unsigned) ch.size(), 24, {}, 0));
    if (w == nullptr) { delete os; return; }
    juce::AudioBuffer<float> b ((int) ch.size(), (int) ch[0].size());
    for (size_t c = 0; c < ch.size(); ++c) b.copyFrom ((int) c, 0, ch[c].data(), (int) ch[c].size());
    w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

inline std::vector<float> readWavMono (const juce::File& f)
{
    juce::AudioFormatManager afm;
    afm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (afm.createReaderFor (f));
    std::vector<float> v;
    if (r == nullptr) return v;
    juce::AudioBuffer<float> b ((int) r->numChannels, (int) r->lengthInSamples);
    r->read (&b, 0, b.getNumSamples(), 0, true, true);
    v.assign (b.getReadPointer (0), b.getReadPointer (0) + b.getNumSamples());
    return v;
}

/** Speech: a stretch of a real recording of the user if it exists (read only, 12 s, the stretch with the most
    speech-like level modulation), else a synthetic voice (glottal pulses through moving formants, syllable envelope). */
inline std::vector<float> loadSpeech (int numSamples, int variant, double targetRmsDb, juce::String* source = nullptr)
{
    std::vector<float> out ((size_t) numSamples, 0.0f);
    bool real = false;
    const juce::File file (speechPath());

    if (speechPath().isNotEmpty() && file.existsAsFile())
    {
        juce::AudioFormatManager afm;
        afm.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> r (afm.createReaderFor (file));
        if (r != nullptr && r->lengthInSamples > 48000 * 400)
        {
            const int len = 48000 * 12;
            double bestScore = -1.0; juce::AudioBuffer<float> best (1, len);
            for (int c = 0; c < 10; ++c)
            {
                const juce::int64 start = (juce::int64) (300 + 450 * c + 17 * variant) * 48000;
                if (start + len >= r->lengthInSamples) break;
                juce::AudioBuffer<float> tmp (2, len);
                r->read (&tmp, 0, len, start, true, true);
                std::vector<float> lv;
                for (int i = 0; i + 480 <= len; i += 480) lv.push_back ((float) toDb (juce::FloatVectorOperations::findMaximum (tmp.getReadPointer (0) + i, 480) * 0.5 + 1.0e-6));
                std::sort (lv.begin(), lv.end());
                const double p90 = lv[lv.size() * 9 / 10], p10 = lv[lv.size() / 10], p50 = lv[lv.size() / 2];
                const double score = (p90 - p10) + (p50 > -55.0 ? 20.0 : -50.0) - (p90 > -3.0 ? 30.0 : 0.0);
                if (score > bestScore) { bestScore = score; best.copyFrom (0, 0, tmp, 0, 0, len); }
            }
            if (bestScore > 0.0)
            {
                real = true;
                for (int i = 0; i < numSamples; ++i)      // looped (12 s)
                    out[(size_t) i] = best.getSample (0, i % len);
            }
        }
    }

    if (! real)
    {
        juce::Random rnd (100 + variant);
        double ph = 0.0, t = 0.0, f0 = 115.0 + 12.0 * variant;
        float z1[3] {}, z2[3] {};
        const double formants[5][3] { { 700, 1200, 2600 }, { 350, 2200, 2900 }, { 500, 1500, 2500 }, { 300, 800, 2300 }, { 650, 1800, 2700 } };
        for (int i = 0; i < numSamples; ++i, t += 1.0 / kSr)
        {
            const double syl = std::max (0.0, std::sin (juce::MathConstants<double>::twoPi * 3.7 * t + 0.4 * std::sin (1.3 * t)));
            const double f = f0 * (1.0 + 0.08 * std::sin (juce::MathConstants<double>::twoPi * 0.9 * t));
            ph += f / kSr; if (ph >= 1.0) ph -= 1.0;
            const double glottal = ph < 0.4 ? std::sin (juce::MathConstants<double>::pi * ph / 0.4) : 0.0;
            const double excite = (glottal - 0.3) * 1.0 + 0.04 * (rnd.nextDouble() - 0.5) + ((int) (t * 3.7 * 2.0) % 5 == 3 ? 0.25 * (rnd.nextDouble() - 0.5) : 0.0);
            const int vowel = (int) (t * 2.5) % 5;
            double y = 0.0;
            for (int k = 0; k < 3; ++k)
            {
                const double w = juce::MathConstants<double>::twoPi * formants[vowel][k] / kSr, r = 0.97 - 0.01 * k;
                const double a1 = -2.0 * r * std::cos (w), a2 = r * r;
                const double o = excite * (1.0 - r) - a1 * z1[k] - a2 * z2[k];
                z2[k] = z1[k]; z1[k] = (float) o;
                y += o;
            }
            out[(size_t) i] = (float) (y * syl);
        }
    }

    if (source != nullptr) *source = real ? "real recording " + file.getFileName() + " (read only)" : "synthetic voice";
    const double r = rmsOf (out);
    if (r > 0.0) { const float g = (float) (std::pow (10.0, targetRmsDb / 20.0) / r); for (auto& s : out) s *= g; }
    return out;
}

/** Stationary low-pass noise (about 2 kHz wide): its second derivative is small and smooth, so a click stands out. */
struct LowPassNoise
{
    explicit LowPassNoise (int seed, float rmsDb = -20.0f) : rnd (seed)
    {
        const auto c = juce::IIRCoefficients::makeLowPass (kSr, 1500.0, 0.8);
        f1.setCoefficients (c); f2.setCoefficients (c);
        gain = (float) std::pow (10.0, rmsDb / 20.0) * 3.2f;   // empirical: white 0.29 rms -> lowpassed ~0.04
    }
    float next() noexcept { return f2.processSingleSampleRaw (f1.processSingleSampleRaw (rnd.nextFloat() * 2.0f - 1.0f)) * gain; }
    juce::Random rnd;
    juce::IIRFilter f1, f2;
    float gain;
};

//==============================================================================
// frequency analysis
inline std::vector<float> averageSpectrumDb (const std::vector<float>& x, size_t a, size_t b, int order = 13)
{
    const int N = 1 << order;
    Fft fft (order);
    std::vector<float> acc ((size_t) N / 2 + 1, 0.0f), buf ((size_t) N * 2);
    int count = 0;
    for (size_t p = a; p + (size_t) N <= std::min (b, x.size()); p += (size_t) N / 2, ++count)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        for (int i = 0; i < N; ++i) buf[(size_t) i] = x[p + (size_t) i] * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) N));
        fft.performRealOnlyForwardTransform (buf.data(), true);
        for (int k = 0; k <= N / 2; ++k) acc[(size_t) k] += buf[(size_t) 2 * k] * buf[(size_t) 2 * k] + buf[(size_t) 2 * k + 1] * buf[(size_t) 2 * k + 1];
    }
    for (auto& v : acc) v = (float) (10.0 * std::log10 (std::max (1.0e-20, (double) v / std::max (1, count)) / ((double) N * N * 0.375)));
    return acc;   // dB re full scale per bin
}

/** Level (dB) of one frequency in x[a..b) (Goertzel, Hann). */
inline double toneLevelDb (const std::vector<float>& x, size_t a, size_t b, double freq)
{
    b = std::min (b, x.size());
    if (b <= a + 16) return -200.0;
    const double w = juce::MathConstants<double>::twoPi * freq / kSr, c = 2.0 * std::cos (w);
    double s1 = 0, s2 = 0, win = 0;
    const size_t n = b - a;
    for (size_t i = 0; i < n; ++i)
    {
        const double h = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (double) i / (double) n);
        const double s = x[a + i] * h + c * s1 - s2;
        s2 = s1; s1 = s; win += h;
    }
    const double re = s1 - s2 * std::cos (w), im = s2 * std::sin (w);
    return toDb (2.0 * std::sqrt (re * re + im * im) / win);
}

//==============================================================================
// room: synthetic impulse response + uniform partitioned convolver (block B, zero extra latency beyond one block)
struct Room
{
    std::vector<float> ir;
    double rt60 = 0.8, peakHz = 1000.0;
    int directDelay = 144;   // 3 ms

    /** kind: "long" (RT60 0.8 s) or "short" (0.25 s). Normalised so that max |H| over 150 Hz - 8 kHz is 1: a loop of gain
        0 dB with a neutral rack rings (unity = the edge of instability). */
    static Room make (const juce::String& kind, int seed)
    {
        Room r;
        r.rt60 = kind == "short" ? 0.25 : 0.8;
        const int len = (int) (r.rt60 * 1.35 * kSr) + r.directDelay + 64;
        r.ir.assign ((size_t) len, 0.0f);
        juce::Random rnd (seed * 7919 + 13);
        r.ir[(size_t) r.directDelay] = 1.0f;
        const double early[][2] { { 7.3, 0.55 }, { 11.1, -0.45 }, { 16.9, 0.38 }, { 23.7, -0.30 }, { 31.0, 0.22 } };
        for (auto& e : early) r.ir[(size_t) (r.directDelay + (int) (e[0] * 48.0))] += (float) e[1];
        const double tau = r.rt60 * kSr / 6.9078;
        float lp = 0.0f;
        for (int n = r.directDelay + 240; n < len; ++n)
        {
            const double t = (double) (n - r.directDelay);
            const float noise = (rnd.nextFloat() * 2.0f - 1.0f) * 0.30f;
            const float a = (float) juce::jlimit (0.12, 0.7, 0.7 * std::exp (-t / (tau * 2.0)) + 0.12);   // gets darker with time
            lp += a * (noise - lp);
            r.ir[(size_t) n] += lp * (float) std::exp (-t / tau);
        }
        // room modes: ringing resonances (this is where a real room starts to howl)
        const double modes[] { 155, 262, 410, 667, 1043, 1580, 2400, 3700 };
        for (double f : modes)
        {
            const double ph = rnd.nextDouble() * 6.2832, mt = tau * 1.25;
            for (int n = r.directDelay + 40; n < len; ++n)
            {
                const double t = (double) (n - r.directDelay);
                r.ir[(size_t) n] += (float) (0.035 * std::sin (juce::MathConstants<double>::twoPi * f * t / kSr + ph) * std::exp (-t / mt));
            }
        }
        double mean = 0.0; for (float v : r.ir) mean += v; mean /= (double) len;
        for (auto& v : r.ir) v -= (float) mean * 0.5f;

        // normalise on the biggest spectral peak, remember where it is
        const int order = 17, N = 1 << order;
        Fft fft (order);
        std::vector<float> buf ((size_t) N * 2, 0.0f);
        for (int i = 0; i < len && i < N; ++i) buf[(size_t) i] = r.ir[(size_t) i];
        fft.performRealOnlyForwardTransform (buf.data(), true);
        double best = 0.0; int bestK = 0;
        for (int k = (int) (150.0 * N / kSr); k < (int) (8000.0 * N / kSr); ++k)
        {
            const double m = std::hypot (buf[(size_t) 2 * k], buf[(size_t) 2 * k + 1]);
            if (m > best) { best = m; bestK = k; }
        }
        for (auto& v : r.ir) v = (float) (v / best);
        r.peakHz = (double) bestK * kSr / N;
        return r;
    }
};

class Convolver
{
public:
    Convolver (const std::vector<float>& ir, int blockSize, float gain)
        : B (blockSize), order ((int) std::lround (std::log2 (2.0 * blockSize))), fft (order), N (2 * blockSize)
    {
        P = ((int) ir.size() + B - 1) / B;
        const int bins = B + 1;
        H.assign ((size_t) P * (size_t) bins * 2, 0.0f);
        used.assign ((size_t) P, 0);
        std::vector<float> buf ((size_t) N * 2);
        for (int p = 0; p < P; ++p)
        {
            std::fill (buf.begin(), buf.end(), 0.0f);
            bool any = false;
            for (int i = 0; i < B; ++i)
            {
                const size_t idx = (size_t) p * (size_t) B + (size_t) i;
                if (idx < ir.size()) { buf[(size_t) i] = ir[idx] * gain; any |= ir[idx] != 0.0f; }
            }
            used[(size_t) p] = any ? 1 : 0;
            fft.performRealOnlyForwardTransform (buf.data(), true);
            std::copy (buf.begin(), buf.begin() + 2 * bins, H.begin() + (size_t) p * (size_t) bins * 2);
        }
        fdl.assign ((size_t) P * (size_t) bins * 2, 0.0f);
        in2.assign ((size_t) N, 0.0f);
        work.assign ((size_t) N * 2, 0.0f);
        acc.assign ((size_t) bins * 2, 0.0f);
    }

    /** Pushes block k of the loudspeaker; out = the room's answer for the SAME time (the caller uses it one block later). */
    void process (const float* in, float* out, float extraGain = 1.0f) noexcept
    {
        const int bins = B + 1;
        std::copy (in2.begin() + B, in2.end(), in2.begin());
        std::copy (in, in + B, in2.begin() + B);
        std::fill (work.begin(), work.end(), 0.0f);
        std::copy (in2.begin(), in2.end(), work.begin());
        fft.performRealOnlyForwardTransform (work.data(), true);
        pos = (pos + 1) % P;
        std::copy (work.begin(), work.begin() + 2 * bins, fdl.begin() + (size_t) pos * (size_t) bins * 2);
        std::fill (acc.begin(), acc.end(), 0.0f);
        for (int p = 0; p < P; ++p)
        {
            if (! used[(size_t) p]) continue;
            const float* x = fdl.data() + (size_t) ((pos - p + P) % P) * (size_t) bins * 2;
            const float* h = H.data() + (size_t) p * (size_t) bins * 2;
            for (int k = 0; k < bins; ++k)
            {
                acc[(size_t) 2 * k]     += x[2 * k] * h[2 * k] - x[2 * k + 1] * h[2 * k + 1];
                acc[(size_t) 2 * k + 1] += x[2 * k] * h[2 * k + 1] + x[2 * k + 1] * h[2 * k];
            }
        }
        std::fill (work.begin(), work.end(), 0.0f);
        std::copy (acc.begin(), acc.end(), work.begin());
        fft.performRealOnlyInverseTransform (work.data());
        for (int i = 0; i < B; ++i) out[i] = work[(size_t) B + (size_t) i] * extraGain;
    }

private:
    int B, order;
    Fft fft;
    int N, P = 0, pos = 0;
    std::vector<float> H, fdl, in2, work, acc;
    std::vector<char> used;
};

//==============================================================================
// howl detection on the loudspeaker feed: windows of 0.5 s, a window "rings" when one frequency holds most of the energy
struct HowlResult { bool howl = false; double tHowl = -1.0, maxDb = -200.0, lastDb = -200.0, tonalHz = 0.0; };

inline HowlResult analyseHowl (const std::vector<float>& spk, double fromSec = 0.0)
{
    HowlResult r;
    const size_t win = 24000, nfft = 16384;
    Fft fft (14);
    std::vector<float> buf (nfft * 2);
    int run = 0;
    for (size_t p = (size_t) (fromSec * kSr); p + win <= spk.size(); p += win)
    {
        const double rms = toDb (rmsOf (spk, p, p + win));
        r.maxDb = std::max (r.maxDb, toDb (*std::max_element (spk.begin() + (long) p, spk.begin() + (long) (p + win), [] (float a, float b) { return std::abs (a) < std::abs (b); })));
        std::fill (buf.begin(), buf.end(), 0.0f);
        for (size_t i = 0; i < nfft; ++i) buf[i] = spk[p + i] * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) nfft));
        fft.performRealOnlyForwardTransform (buf.data(), true);
        double total = 0, peak = 0; size_t pk = 0;
        for (size_t k = 8; k < nfft / 2; ++k)
        {
            const double m = (double) buf[2 * k] * buf[2 * k] + (double) buf[2 * k + 1] * buf[2 * k + 1];
            total += m; if (m > peak) { peak = m; pk = k; }
        }
        double near = 0;
        for (size_t k = pk > 4 ? pk - 4 : 0; k <= pk + 4 && k < nfft / 2; ++k) near += (double) buf[2 * k] * buf[2 * k] + (double) buf[2 * k + 1] * buf[2 * k + 1];
        const bool ringing = (near > 0.5 * total && rms > -32.0) || rms > -8.0;
        run = ringing ? run + 1 : 0;
        r.lastDb = rms;
        if (run >= 2 && ! r.howl) { r.howl = true; r.tHowl = (double) (p - win) / kSr; r.tonalHz = (double) pk * kSr / (double) nfft; }
    }
    return r;
}

//==============================================================================
// chains: what stands between the microphone and the loudspeaker
struct Chain
{
    virtual ~Chain() = default;
    virtual void block (const float* const* in, float* const* out, int n) = 0;
    juce::String note;
};

inline std::unique_ptr<juce::AudioPluginInstance> makePlugin (juce::AudioPluginFormatManager& fm, const juce::String& fmt, int bs)
{
    juce::OwnedArray<juce::PluginDescription> found;
    const juce::String path = fmt == "au" ? kAu : kVst3;
    for (auto* f : fm.getFormats())
        if (f->getName() == (fmt == "au" ? "AudioUnit" : "VST3"))
            f->findAllTypesForFile (found, path);
    if (found.isEmpty()) return nullptr;
    juce::String err;
    auto p = fm.createPluginInstance (*found[0], kSr, bs, err);
    if (p == nullptr) std::cout << "  create failed: " << err << std::endl;
    return p;
}

/** The real engine: one rack per microphone, plugins in its slots (the path of a show). */
struct EngineChain final : Chain
{
    EngineChain (juce::AudioPluginFormatManager& fm, const juce::StringArray& plugins, int mics, int bs)
    {
        engine = new AudioEngine();   // never destroyed (see the header)
        engine->presetWorkerThreads (0);
        for (int m = 0; m < mics; ++m)
        {
            auto& rack = engine->addRack();
            rack.inputChannel = m; rack.stereoInput = false;
            rack.outputChannel = m; rack.stereoOutput = false;
            int slot = 0;
            for (auto& fmt : plugins)
            {
                auto p = makePlugin (fm, fmt, bs);
                if (p == nullptr) { ok = false; return; }
                Rack::configurePlugin (*p, kSr, bs);
                rack.setPlugin (slot++, std::move (p));
            }
        }
        engine->prepare (kSr, bs, {});
        ctx = {};
    }
    void block (const float* const* in, float* const* out, int n) override
    {
        engine->audioDeviceIOCallbackWithContext (in, nIns, out, nIns, n, ctx);
    }
    AudioEngine* engine = nullptr;
    juce::AudioIODeviceCallbackContext ctx;
    int nIns = 1;
    bool ok = true;
};

/** The same plugin alone: created, prepared and called by a bare loop (no StageRack, no hop thread, no bypass logic). */
struct HostChain final : Chain
{
    HostChain (juce::AudioPluginFormatManager& fm, const juce::StringArray& plugins, int mics, int bs)
    {
        for (int m = 0; m < mics; ++m)
        {
            chains.emplace_back();
            for (auto& fmt : plugins)
            {
                auto p = makePlugin (fm, fmt, bs);
                if (p == nullptr) { ok = false; return; }
                Rack::configurePlugin (*p, kSr, bs);
                p->prepareToPlay (kSr, bs);
                chains.back().push_back (p.release());   // leaked on purpose
            }
        }
        buf.setSize (2, bs);
    }
    void block (const float* const* in, float* const* out, int n) override
    {
        for (size_t m = 0; m < chains.size(); ++m)
        {
            buf.copyFrom (0, 0, in[m], n);
            buf.copyFrom (1, 0, in[m], n);
            for (auto* p : chains[m])
            {
                juce::MidiBuffer midi;
                p->processBlock (buf, midi);
            }
            for (int i = 0; i < n; ++i) out[m][i] = 0.5f * (buf.getSample (0, i) + buf.getSample (1, i));
        }
    }
    std::vector<std::vector<juce::AudioPluginInstance*>> chains;
    juce::AudioBuffer<float> buf { 2, 64 };
    bool ok = true;
};

//==============================================================================
// a trial = one run of the virtual loop (worker process)
using Spec = std::map<juce::String, juce::String>;

inline juce::String specGet (const Spec& s, const juce::String& k, const juce::String& def = {})
{
    auto it = s.find (k);
    return it != s.end() ? it->second : def;
}

inline void printKV (const juce::String& tag, const std::vector<std::pair<juce::String, juce::String>>& kv)
{
    juce::String line = tag;
    for (auto& p : kv) line << " " << p.first << "=" << p.second;
    std::cout << line << std::endl;
}

inline int runWorker (const juce::StringArray& args)
{
    Spec s;
    for (auto& a : args)
        if (a.contains ("=") && ! a.startsWith ("--")) s[a.upToFirstOccurrenceOf ("=", false, false)] = a.fromFirstOccurrenceOf ("=", false, false);

    const auto scen = specGet (s, "scen", "loop"), chainName = specGet (s, "chain", "none"), host = specGet (s, "host", "app"), roomKind = specGet (s, "room", "long");
    const int bs = specGet (s, "bs", "32").getIntValue(), mics = specGet (s, "mics", "1").getIntValue(), seed = specGet (s, "seed", "1").getIntValue();
    const double gDb = specGet (s, "g", "-6").getDoubleValue(), secs = specGet (s, "secs", "14").getDoubleValue();
    const auto rec = specGet (s, "rec");
    if (s.count ("speech")) speechPath() = specGet (s, "speech");

    juce::AudioPluginFormatManager fm;
    PluginManager::addAllFormats (fm);

    juce::StringArray plugins;
    if (chainName == "vst3") plugins.add ("vst3");
    else if (chainName == "au") plugins.add ("au");
    else if (chainName == "vst3x2") plugins.addArray ({ "vst3", "vst3" });
    else if (chainName == "mixed2") plugins.addArray ({ "vst3", "au" });

    std::unique_ptr<Chain> chain;
    if (host == "alone" && ! plugins.isEmpty())
    {
        auto c = std::make_unique<HostChain> (fm, plugins, mics, bs);
        if (! c->ok) { std::cout << "AQRESULT error=plugin_not_found" << std::endl; return 1; }
        chain = std::move (c);
    }
    else
    {
        auto c = std::make_unique<EngineChain> (fm, plugins, mics, bs);
        if (! c->ok) { std::cout << "AQRESULT error=plugin_not_found" << std::endl; return 1; }
        c->nIns = mics;
        chain = std::move (c);
    }

    const int total = (int) (secs * kSr) / bs * bs, pre = (int) kSr / bs * bs;
    const double tOn = specGet (s, "ton", "3").getDoubleValue(), tOff = specGet (s, "toff", "9").getDoubleValue();
    const double tStep = specGet (s, "tstep", "4").getDoubleValue(), gLo = specGet (s, "glo", "-8").getDoubleValue();
    const bool open = scen == "open";

    juce::String srcName;
    std::vector<std::vector<float>> src ((size_t) mics);
    juce::Random noiseRnd (seed * 31 + 5);
    for (int m = 0; m < mics; ++m)
    {
        if (scen == "whistle") src[(size_t) m].assign ((size_t) total, 0.0f);
        else src[(size_t) m] = loadSpeech (total, seed + m, specGet (s, "speechdb", open ? "-26" : "-30").getDoubleValue(), &srcName);
    }

    // the room: one path per (loudspeaker j -> mic i); the direct one (j == i) at full level, the cross ones 6 dB down
    const auto room0 = Room::make (roomKind, seed);
    std::vector<std::unique_ptr<Convolver>> conv ((size_t) mics * (size_t) mics);
    std::vector<Room> rooms;
    for (int j = 0; j < mics; ++j)
        for (int i = 0; i < mics; ++i)
        {
            rooms.push_back (j == i ? room0 : Room::make (roomKind, seed + 10 * (j * mics + i) + 1));
            conv[(size_t) (j * mics + i)] = std::make_unique<Convolver> (rooms.back().ir, bs, j == i ? 1.0f : 0.5f);
        }

    std::vector<std::vector<float>> micRec ((size_t) mics), outRec ((size_t) mics);
    for (int m = 0; m < mics; ++m) { micRec[(size_t) m].reserve ((size_t) total); outRec[(size_t) m].reserve ((size_t) total); }

    std::vector<std::vector<float>> micBuf ((size_t) mics, std::vector<float> ((size_t) bs)), outBuf = micBuf, roomIn = micBuf, tmp = micBuf;
    std::vector<const float*> inPtr; std::vector<float*> outPtr;
    for (int m = 0; m < mics; ++m) { inPtr.push_back (micBuf[(size_t) m].data()); outPtr.push_back (outBuf[(size_t) m].data()); }
    std::vector<float> micNoiseDummy;
    const double whistleHz = room0.peakHz;
    float curG = (float) std::pow (10.0, (scen == "step" ? gLo : gDb) / 20.0);
    const float gTarget = (float) std::pow (10.0, gDb / 20.0), gStart = curG;
    double whPhase = 0.0;

    struct Io final : juce::Thread { std::function<void()> fn; Io() : juce::Thread ("aq io") {} void run() override { fn(); } } io;
    io.fn = [&]
    {
        const auto period = std::chrono::nanoseconds ((juce::int64) (1.0e9 * bs / kSr));
        auto next = std::chrono::steady_clock::now();
        for (int pos = -pre; pos < total; pos += bs)
        {
            const bool live = pos >= 0;
            for (int m = 0; m < mics; ++m)
                for (int i = 0; i < bs; ++i)
                {
                    float v = (noiseRnd.nextFloat() * 2.0f - 1.0f) * 3.0e-5f;   // mic noise floor, -90 dBFS
                    if (live) v += src[(size_t) m][(size_t) (pos + i)] * (open ? 1.0f : 1.0f) + roomIn[(size_t) m][(size_t) i];
                    if (live && scen == "whistle" && pos + i >= (int) (tOn * kSr) && pos + i < (int) (tOff * kSr))
                    {
                        whPhase += juce::MathConstants<double>::twoPi * whistleHz / kSr;
                        if (m == 0) v += (float) (0.03 * std::sin (whPhase));
                    }
                    micBuf[(size_t) m][(size_t) i] = v;
                }
            chain->block (inPtr.data(), outPtr.data(), bs);

            // loudspeaker: soft clip, then the room (heard one block later); the loop gain may move (step scenario)
            if (live && scen == "step")
                curG = (float) std::pow (10.0, (pos < (int) (tStep * kSr) ? gLo : gDb) / 20.0);
            for (int m = 0; m < mics; ++m)
            {
                if (live) { micRec[(size_t) m].insert (micRec[(size_t) m].end(), micBuf[(size_t) m].begin(), micBuf[(size_t) m].end()); outRec[(size_t) m].insert (outRec[(size_t) m].end(), outBuf[(size_t) m].begin(), outBuf[(size_t) m].end()); }
                for (int i = 0; i < bs; ++i)
                    tmp[(size_t) m][(size_t) i] = std::isfinite (outBuf[(size_t) m][(size_t) i]) ? std::tanh (outBuf[(size_t) m][(size_t) i]) : 0.0f;
            }
            for (int i2 = 0; i2 < mics; ++i2)
            {
                std::fill (roomIn[(size_t) i2].begin(), roomIn[(size_t) i2].end(), 0.0f);
                for (int j = 0; j < mics; ++j)
                {
                    std::vector<float> r ((size_t) bs);
                    conv[(size_t) (j * mics + i2)]->process (tmp[(size_t) j].data(), r.data(), open ? 0.0f : curG);
                    for (int i = 0; i < bs; ++i) roomIn[(size_t) i2][(size_t) i] += r[(size_t) i];
                }
            }
            next += period;
            std::this_thread::sleep_until (next);
        }
    };
    (void) gStart; (void) gTarget;
    io.startRealtimeThread (juce::Thread::RealtimeOptions{}.withPriority (10).withApproximateAudioProcessingTime (bs, kSr));
    while (io.isThreadRunning()) juce::Thread::sleep (20);

    // ---- results
    std::vector<std::pair<juce::String, juce::String>> kv;
    auto f = [] (double v, int d = 2) { return juce::String (v, d); };
    kv.push_back ({ "scen", scen }); kv.push_back ({ "chain", chainName }); kv.push_back ({ "host", host });
    kv.push_back ({ "room", roomKind }); kv.push_back ({ "mics", juce::String (mics) });
    kv.push_back ({ "g", f (gDb, 2) }); kv.push_back ({ "bs", juce::String (bs) });
    kv.push_back ({ "peakhz", f (room0.peakHz, 0) });

    bool bad = false;
    for (auto& v : outRec[0]) if (! std::isfinite (v)) { bad = true; break; }
    kv.push_back ({ "nonfinite", bad ? "1" : "0" });

    if (scen == "loop" || scen == "step")
    {
        const auto h = analyseHowl (outRec[0], scen == "step" ? tStep - 0.5 : 0.0);
        kv.push_back ({ "howl", h.howl ? "1" : "0" });
        kv.push_back ({ "thowl", f (h.tHowl, 2) });
        kv.push_back ({ "maxdb", f (h.maxDb, 1) });
        kv.push_back ({ "lastdb", f (h.lastDb, 1) });
        kv.push_back ({ "tonalhz", f (h.tonalHz, 0) });
        if (scen == "step")
        {
            // level of the loudspeaker feed after the step: peak and how long it stays loud
            const size_t a = (size_t) (tStep * kSr);
            double peak = -200; int loud = 0;
            for (size_t p = a; p + 2400 <= outRec[0].size(); p += 2400)
            {
                const double l = toDb (rmsOf (outRec[0], p, p + 2400));
                peak = std::max (peak, l); loud += l > -20.0 ? 1 : 0;
            }
            kv.push_back ({ "post_peak_db", f (peak, 1) });
            kv.push_back ({ "post_loud_s", f (loud * 0.05, 2) });
        }
    }
    else if (scen == "whistle")
    {
        // level of the whistle frequency on the loudspeaker feed, every 50 ms
        std::vector<double> lvl;   // every 10 ms
        const size_t w = 480;
        for (size_t p = 0; p + w <= outRec[0].size(); p += w) lvl.push_back (toneLevelDb (outRec[0], p, p + w, whistleHz));
        const int i0 = (int) (tOn / 0.01), i1 = (int) (tOff / 0.01);
        double p0 = -200; for (int i = i0; i < i0 + 3 && i < (int) lvl.size(); ++i) p0 = std::max (p0, lvl[(size_t) i]);
        double pend = 0; int n = 0; for (int i = i1 - 100; i < i1 && i < (int) lvl.size(); ++i, ++n) pend += lvl[(size_t) i]; pend /= std::max (1, n);
        auto timeBelow = [&] (double drop) { for (int i = i0; i < i1 && i < (int) lvl.size(); ++i) { bool stay = true; for (int k = i; k < std::min (i1, i + 20) && k < (int) lvl.size(); ++k) stay &= lvl[(size_t) k] < p0 - drop; if (stay) return (i - i0) * 0.01; } return -1.0; };
        kv.push_back ({ "p0db", f (p0, 1) }); kv.push_back ({ "pend_db", f (pend, 1) }); kv.push_back ({ "reduction_db", f (p0 - pend, 1) });
        kv.push_back ({ "t6_s", f (timeBelow (6.0), 3) }); kv.push_back ({ "t10_s", f (timeBelow (10.0), 3) }); kv.push_back ({ "t15_s", f (timeBelow (15.0), 3) });
        if (rec.isNotEmpty())
        {
            juce::String csv = "t,level_db\n";
            for (size_t i = 0; i < lvl.size(); ++i) csv << f ((double) i * 0.01, 2) << "," << f (lvl[i], 2) << "\n";
            juce::File (rec + ".csv").getParentDirectory().createDirectory();
            juce::File (rec + ".csv").replaceWithText (csv.replace ("\r", ""));
        }
    }
    else if (open)
    {
        // speech through the chain, no feedback: what the chain does to the voice
        const size_t a = (size_t) kSr, b = outRec[0].size();
        std::vector<float> diff (b - a);
        for (size_t i = a; i < b; ++i) diff[i - a] = outRec[0][i] - micRec[0][i];
        const double rin = rmsOf (micRec[0], a, b), rout = rmsOf (outRec[0], a, b), rd = rmsOf (diff);
        kv.push_back ({ "level_db", f (toDb (rout) - toDb (rin), 2) });
        kv.push_back ({ "diff_db", f (toDb (rd) - toDb (rin), 1) });
        const auto sin = averageSpectrumDb (micRec[0], a, b), sout = averageSpectrumDb (outRec[0], a, b);
        double lsd = 0, worst = 0; int cnt = 0;
        for (size_t k = (size_t) (100.0 * 8192 / kSr); k < (size_t) (8000.0 * 8192 / kSr); ++k)
        {
            const double d = sout[k] - sin[k]; lsd += d * d; ++cnt; worst = std::max (worst, std::abs (d));
        }
        kv.push_back ({ "lsd_db", f (std::sqrt (lsd / std::max (1, cnt)), 2) });
        kv.push_back ({ "maxdev_db", f (worst, 1) });
        // transients: the largest sample-to-sample jump of the difference (clicks added by the chain)
        double maxjump = 0; for (size_t i = 1; i < diff.size(); ++i) maxjump = std::max (maxjump, (double) std::abs (diff[i] - diff[i - 1]));
        kv.push_back ({ "diff_maxjump_db", f (toDb (maxjump), 1) });
        if (s.count ("cmp"))
        {
            const auto ref = readWavMono (juce::File (specGet (s, "cmp")));
            if (ref.size() >= b)
            {
                std::vector<float> d2 (b - a);
                for (size_t i = a; i < b; ++i) d2[i - a] = outRec[0][i] - ref[i];
                kv.push_back ({ "vsref_db", f (toDb (rmsOf (d2)) - toDb (rout), 1) });
                kv.push_back ({ "vsref_max_db", f (toDb (*std::max_element (d2.begin(), d2.end(), [] (float x, float y) { return std::abs (x) < std::abs (y); })), 1) });
            }
        }
    }

    if (rec.isNotEmpty() && (scen == "loop" || scen == "step" || open || scen == "whistle"))
    {
        writeWav (juce::File (rec + "-mic.wav"), { micRec[0] });
        writeWav (juce::File (rec + "-out.wav"), { outRec[0] });
    }
    printKV ("AQRESULT", kv);
    std::fflush (nullptr);
    std::_Exit (0);
}

//==============================================================================
// orchestrator
struct Result { Spec spec; std::map<juce::String, juce::String> v; bool ok = false; juce::String cmd; };

inline double num (const Result& r, const juce::String& k, double def = 0.0)
{
    auto it = r.v.find (k);
    return it != r.v.end() ? it->second.getDoubleValue() : def;
}

class Battery
{
public:
    explicit Battery (const juce::StringArray& a) : args (a)
    {
        jobs = args.indexOf ("--jobs") >= 0 ? juce::jlimit (1, 8, args[args.indexOf ("--jobs") + 1].getIntValue()) : 4;
        quick = args.contains ("--quick");
        if (const auto i = args.indexOf ("--speech"); i >= 0) speechPath() = args[i + 1];
        else if (const auto e = juce::SystemStats::getEnvironmentVariable ("STAGERACK_AQ_SPEECH", {}); e.isNotEmpty()) speechPath() = e;
        outDir = args.indexOf ("--out") >= 0 ? juce::File (args[args.indexOf ("--out") + 1])
                                             : juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Documents/StageRack Reports/audio-quality")
                                                   .getChildFile (juce::Time::getCurrentTime().formatted ("%Y-%m-%d_%H%M%S"));
        outDir.createDirectory();
        only = args.indexOf ("--only") >= 0 ? juce::StringArray::fromTokens (args[args.indexOf ("--only") + 1], ",", "") : juce::StringArray { "b1", "b2", "c" };
    }

    int run()
    {
        say ("StageRack audio quality battery -> " + outDir.getFullPathName());
        say ("  no audio device is opened; speech: " + describeSpeech());
        if (only.contains ("b1")) b1();
        if (only.contains ("b2")) b2();
        if (only.contains ("c")) c();
        outDir.getChildFile ("report.txt").replaceWithText (report.replace ("\r", ""));
        say ("\nreport: " + outDir.getChildFile ("report.txt").getFullPathName());
        say (failures == 0 ? "RESULT: all checks passed" : "RESULT: " + juce::String (failures) + " check(s) FAILED");
        std::fflush (nullptr);
        std::_Exit (failures == 0 ? 0 : 1);
    }

private:
    juce::StringArray args, only;
    juce::File outDir;
    int jobs = 4, failures = 0;
    bool quick = false;
    juce::String report;

    void say (const juce::String& s) { std::cout << s << std::endl; report << s << "\n"; }
    void check (bool ok, const juce::String& what) { say ((ok ? "  PASS  " : "  FAIL  ") + what); failures += ok ? 0 : 1; }
    static juce::String describeSpeech() { juce::String n; loadSpeech (48000, 0, -26, &n); return n; }
    static juce::String fix (double v, int d = 1) { return juce::String (v, d); }

    // ---- running workers
    Result runOne (Spec s) { return runMany ({ s })[0]; }

    std::vector<Result> runMany (std::vector<Spec> specs)
    {
        const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName();
        std::vector<Result> results (specs.size());
        std::vector<std::unique_ptr<juce::ChildProcess>> procs (specs.size());
        std::vector<double> started (specs.size(), 0.0);
        size_t next = 0, finished = 0;
        while (finished < specs.size())
        {
            int running = 0;
            for (auto& p : procs) running += (p != nullptr && p->isRunning()) ? 1 : 0;
            while (running < jobs && next < specs.size())
            {
                juce::StringArray a { exe, "--audio-quality-test", "--aq-worker" };
                for (auto& kv : specs[next]) a.add (kv.first + "=" + kv.second);
                if (speechPath().isNotEmpty()) a.add ("speech=" + speechPath());
                results[next].spec = specs[next];
                results[next].cmd = a.joinIntoString (" ");
                procs[next] = std::make_unique<juce::ChildProcess>();
                procs[next]->start (a);
                started[next] = juce::Time::getMillisecondCounterHiRes();
                ++next; ++running;
            }
            for (size_t i = 0; i < next; ++i)
                if (procs[i] != nullptr && ! procs[i]->isRunning())
                {
                    const auto out = procs[i]->readAllProcessOutput();
                    procs[i].reset();
                    for (auto& line : juce::StringArray::fromLines (out))
                        if (line.startsWith ("AQRESULT "))
                        {
                            results[i].ok = true;
                            for (auto& tok : juce::StringArray::fromTokens (line.fromFirstOccurrenceOf ("AQRESULT ", false, false), " ", ""))
                                if (tok.contains ("=")) results[i].v[tok.upToFirstOccurrenceOf ("=", false, false)] = tok.fromFirstOccurrenceOf ("=", false, false);
                        }
                    ++finished;
                }
                else if (procs[i] != nullptr && juce::Time::getMillisecondCounterHiRes() - started[i] > 240000.0)
                {
                    procs[i]->kill();
                }
            juce::Thread::sleep (100);
        }
        return results;
    }

    static Spec spec (std::initializer_list<std::pair<const char*, juce::String>> l) { Spec s; for (auto& p : l) s[p.first] = p.second; return s; }

    //==========================================================================
    // B1 - null test
    void b1()
    {
        say ("\n=== B1 null test: every plugin in bypass must return the input bit for bit, latency 0 ===");
        juce::AudioPluginFormatManager fm;
        PluginManager::addAllFormats (fm);
        for (int variant = 0; variant < 3; ++variant)
        {
            // variant 0: plugins bypassed from the start; 1: running for 3 s, then bypassed; 2: whole rack bypassed after running
            const int bs = 32;
            auto* engine = new AudioEngine();
            engine->presetWorkerThreads (0);
            auto& rack = engine->addRack();
            rack.inputChannel = 0; rack.stereoInput = false; rack.outputChannel = 0; rack.stereoOutput = false;
            int slot = 0;
            for (auto fmt : { "vst3", "au", "vst3" })
                if (auto p = makePlugin (fm, fmt, bs)) { Rack::configurePlugin (*p, kSr, bs); rack.setPlugin (slot++, std::move (p)); }
            engine->prepare (kSr, bs, {});
            if (variant == 0) for (int sl = 0; sl < slot; ++sl) rack.getSlot (sl).bypassed = true;

            if (variant == 0)
            {
                // positive control: with the plugins active and the fader at -6 dB the same comparison must see a difference
                for (int sl = 0; sl < slot; ++sl) rack.getSlot (sl).bypassed = false;
                rack.gainDb = -6.0f;
                juce::AudioIODeviceCallbackContext c0; std::vector<float> a0 (bs, 0.05f), o0 (bs); const float* ap = a0.data(); float* oq = o0.data();
                for (int b = 0; b < 600; ++b) { engine->audioDeviceIOCallbackWithContext (&ap, 1, &oq, 1, bs, c0); std::this_thread::sleep_for (std::chrono::microseconds (600)); }
                check (std::abs (o0[0] - a0[0]) > 0.01f, "control: the same test sees a difference when the rack is not bypassed (fader -6 dB)");
                rack.gainDb = 0.0f;
                for (int sl = 0; sl < slot; ++sl) rack.getSlot (sl).bypassed = true;
                for (int b = 0; b < 600; ++b) { engine->audioDeviceIOCallbackWithContext (&ap, 1, &oq, 1, bs, c0); std::this_thread::sleep_for (std::chrono::microseconds (600)); }
            }
            juce::AudioIODeviceCallbackContext ctx;
            std::vector<float> in (bs), out (bs);
            const float* ip = in.data(); float* op = out.data();
            const auto speech = loadSpeech (48000 * 10, 1, -20);
            juce::Random rnd (4);
            auto feed = [&] (int pos, bool noise) { for (int i = 0; i < bs; ++i) in[(size_t) i] = noise ? rnd.nextFloat() * 0.2f - 0.1f : speech[(size_t) (pos + i) % speech.size()]; };

            if (variant > 0)
            {
                const auto t0 = std::chrono::steady_clock::now();
                for (int b = 0; b < 3 * 48000 / bs; ++b)
                {
                    feed (b * bs, true);
                    engine->audioDeviceIOCallbackWithContext (&ip, 1, &op, 1, bs, ctx);
                    std::this_thread::sleep_until (t0 + std::chrono::nanoseconds ((juce::int64) (1.0e9 * (b + 1) * bs / kSr)));
                }
                if (variant == 1) for (int sl = 0; sl < slot; ++sl) rack.getSlot (sl).bypassed = true;
                else rack.bypassed = true;
            }

            // settle (fade + drain), then compare noise and speech
            for (int b = 0; b < 2 * 48000 / bs; ++b) { feed (b * bs, true); engine->audioDeviceIOCallbackWithContext (&ip, 1, &op, 1, bs, ctx); std::this_thread::sleep_for (std::chrono::microseconds (600)); }
            for (int kind = 0; kind < 2; ++kind)
            {
                size_t diffs = 0; double maxd = 0; std::vector<float> a, b2;
                for (int b = 0; b < 6 * 48000 / bs; ++b)
                {
                    feed (b * bs, kind == 0);
                    engine->audioDeviceIOCallbackWithContext (&ip, 1, &op, 1, bs, ctx);
                    for (int i = 0; i < bs; ++i)
                    {
                        if (out[(size_t) i] != in[(size_t) i]) { ++diffs; maxd = std::max (maxd, (double) std::abs (out[(size_t) i] - in[(size_t) i])); }
                        if (b < 2000) { a.push_back (in[(size_t) i]); b2.push_back (out[(size_t) i]); }
                    }
                }
                // latency: lag of the cross-correlation peak, -4..+64 samples
                int bestLag = 0; double bestC = -1e30;
                for (int lag = -4; lag <= 64; ++lag)
                {
                    double c = 0; for (size_t i = 100; i + 100 < a.size(); ++i) c += (double) a[i] * b2[(size_t) ((long) i + lag)];
                    if (c > bestC) { bestC = c; bestLag = lag; }
                }
                const juce::String what = juce::String (variant == 0 ? "bypassed from the start" : variant == 1 ? "all 3 plugins switched to bypass while running" : "whole rack bypass while running")
                                          + ", " + (kind == 0 ? "noise" : "speech");
                check (diffs == 0 && bestLag == 0, what + ": " + juce::String ((int) diffs) + " samples differ (max " + fix (toDb (maxd), 1) + " dBFS), latency " + juce::String (bestLag) + " samples");
            }
        }
    }

    //==========================================================================
    // B2 - continuity during edits
    struct Detector
    {
        // runs on the audio thread; events are read by the test after each edit
        struct Event { juce::uint64 at; int kind; float val; float jumpDb; };
        double clickLimit = 0.01;   // sample jump that makes a click (0.01 = -40 dBFS, 20 dB under the -20 dBFS signal)   // 0 click, 1 level step, 2 gap, 3 non-finite, 4 denormal
        std::vector<Event> events = std::vector<Event> (8192);
        std::atomic<int> count { 0 };
        juce::uint64 sample = 0;
        double curJump = 0, y1 = 0, y2 = 0, scale = 1.0e-3, win = 0, prevWin = -1;
        int winN = 0, zeros = 0; juce::uint64 lastClick = 0;
        double worstRatio = 0;
        void push (juce::uint64 at, int kind, float v) { const int i = count.load(); if (i < (int) events.size()) { events[(size_t) i] = { at, kind, v, (float) toDb (curJump) }; count.store (i + 1); } }
        void feed (const float* x, int n, bool expectSound)
        {
            for (int i = 0; i < n; ++i, ++sample)
            {
                const float v = x[i];
                curJump = std::abs ((double) v - y1);
                if (! std::isfinite (v)) { push (sample, 3, 0); continue; }
                if (v != 0.0f && std::abs (v) < 1.17549435e-38f) push (sample, 4, v);
                const double d2 = (double) v - 2.0 * y1 + y2;
                const double ratio = std::abs (d2) / scale;
                if (sample > 4800 && std::abs (d2) > 1.0e-3 && ratio > 12.0 && sample - lastClick > 96) { push (sample, (ratio > 25.0 && curJump > clickLimit) ? 0 : 5, (float) ratio); lastClick = sample; }   // 0 = click: > 25x its surroundings AND a sample jump above -40 dBFS (20 dB under the signal); 5 = small, counted apart
                if (sample > 4800) worstRatio = std::max (worstRatio, ratio);
                scale += (std::min (std::abs (d2), scale * 4.0) - scale) * (1.0 / 960.0);   // ~20 ms
                scale = std::max (scale, 1.0e-5);
                y2 = y1; y1 = v;
                zeros = v == 0.0f ? zeros + 1 : 0;
                if (zeros == 12 && expectSound && sample > 4800) push (sample, 2, 0);
                win += (double) v * v;
                if (++winN == 1920)
                {
                    if (prevWin > 1.0e-12 && win > 1.0e-12 && sample > 9600)
                    {
                        const double step = 10.0 * std::log10 (win / prevWin);
                        if (std::abs (step) > 4.0) push (sample, 1, (float) step);
                    }
                    prevWin = win; win = 0; winN = 0;
                }
            }
        }
    };

    void b2()
    {
        say ("\n=== B2 continuity: clicks / level steps / gaps / NaN / denormals on the outputs during edits ===");
        say ("  signal: stationary low-pass noise (-20 dBFS), racks ch0 [DF VST3 + DF AU], ch1 [DF AU] (bystander), ch2 [DF VST3] (the one that is duplicated)");
        say ("  detector: |second derivative| > 12x its 20 ms average (click, counted when > 25x and the sample jump is above -40 dBFS); 40 ms RMS step > 4 dB; 12 zeros in a row (gap); non-finite; denormal");
        {
            // the detector itself: a hard switch (the signal jumps by 0.05 for the rest of the block) must be seen, plain noise and a 10 ms crossfade must not
            Detector d; LowPassNoise n (9); std::vector<float> x (48000);
            for (auto& v : x) v = n.next();
            d.feed (x.data(), 24000, true);
            const int before = d.count.load();
            for (int i = 24000; i < 36000; ++i) x[(size_t) i] += 0.05f;
            d.feed (x.data() + 24000, 24000, true);
            int clicks = 0; for (int i = before; i < d.count.load(); ++i) clicks += d.events[(size_t) i].kind == 0 ? 1 : 0;
            check (before == 0 && clicks == 2, "detector self-check: noise alone no event (" + juce::String (before) + "), a +0.05 offset for 0.25 s (two jumps) gives " + juce::String (clicks) + " clicks");
        }
        juce::AudioPluginFormatManager fm;
        PluginManager::addAllFormats (fm);

        for (const int bs : quick ? std::vector<int> { 32 } : std::vector<int> { 32, 16 })
        {
            auto* engine = new AudioEngine();
            auto* pm = new PluginManager();
            auto* session = new Session (*engine, *pm);
            engine->prepare (kSr, bs, {});
            session->newSession();
            auto& r0 = engine->getRack (0);
            auto& r1 = session->addRack();
            auto& r2 = session->addRack();
            Rack* rs[3] { &r0, &r1, &r2 };
            for (int i = 0; i < 3; ++i) { rs[i]->inputChannel = i; rs[i]->stereoInput = false; rs[i]->outputChannel = i; rs[i]->stereoOutput = false; }

            juce::PluginDescription dVst3, dAu;
            for (auto* f : fm.getFormats())
            {
                juce::OwnedArray<juce::PluginDescription> found;
                if (f->getName() == "VST3") { f->findAllTypesForFile (found, kVst3); if (found.size()) dVst3 = *found[0]; }
                if (f->getName() == "AudioUnit") { f->findAllTypesForFile (found, kAu); if (found.size()) dAu = *found[0]; }
            }
            auto pump = [&] (int ms) { CFRunLoopRunInMode (kCFRunLoopDefaultMode, ms / 1000.0, false); };
            auto settle = [&] { for (int i = 0; i < 300 && session->getPendingLoads() > 0; ++i) pump (20); pump (50); };
            session->loadPlugin (r0, 0, dVst3); session->loadPlugin (r0, 1, dAu);
            session->loadPlugin (r1, 0, dAu); session->loadPlugin (r2, 0, dVst3);
            settle();
            r1.gainDb = 0; r0.gainDb = 0; r2.gainDb = 0;
            session->addScene ("A");
            r0.getSlot (1).bypassed = true;
            session->addScene ("B");
            session->recallScene (0);

            Detector det[3];
            std::atomic<bool> stop { false };
            std::atomic<juce::uint64> blocks { 0 };
            struct Io final : juce::Thread { std::function<void()> fn; Io() : juce::Thread ("aq io") {} void run() override { fn(); } } io;
            io.fn = [&]
            {
                LowPassNoise n0 (1), n1 (2), n2 (3);
                std::vector<float> a ((size_t) bs), b ((size_t) bs), c ((size_t) bs), oa ((size_t) bs), ob ((size_t) bs), oc ((size_t) bs);
                const float* ins[3] { a.data(), b.data(), c.data() }; float* outs[3] { oa.data(), ob.data(), oc.data() };
                juce::AudioIODeviceCallbackContext ctx;
                const auto period = std::chrono::nanoseconds ((juce::int64) (1.0e9 * bs / kSr));
                auto next = std::chrono::steady_clock::now();
                while (! stop)
                {
                    for (int i = 0; i < bs; ++i) { a[(size_t) i] = n0.next(); b[(size_t) i] = n1.next(); c[(size_t) i] = n2.next(); }
                    engine->audioDeviceIOCallbackWithContext (ins, 3, outs, 3, bs, ctx);
                    det[0].feed (oa.data(), bs, ! r0.muted.load()); det[1].feed (ob.data(), bs, ! r1.muted.load()); det[2].feed (oc.data(), bs, false);
                    blocks.fetch_add (1);
                    next += period;
                    std::this_thread::sleep_until (next);
                }
            };
            io.startRealtimeThread (juce::Thread::RealtimeOptions{}.withPriority (10).withApproximateAudioProcessingTime (bs, kSr));
            pump (2500);

            juce::uint64 editAt[3] {};
            int baseSteps = 0;
            struct Edit { juce::String name; std::function<void()> go; bool levelStepExpected; };   // levelStepExpected: the edit really changes the level (DF at 100% takes ~3 dB off this noise); only clicks are judged
            std::vector<Edit> edits;
            edits.push_back ({ "control: nothing happens", [&] {}, false });
            const auto onlyEdit = juce::SystemStats::getEnvironmentVariable ("AQ_EDIT", {});   // debugging: run only the edits whose name contains this
            edits.push_back ({ "duplicate rack (ch2)", [&] { session->duplicateRacks ({ r2.getId() }); settle(); }, false });
            edits.push_back ({ "delete the copy", [&] { for (int i = engine->getNumRacks() - 1; i >= 3; --i) { session->removeRack (engine->getRack (i)); } pump (100); }, false });
            edits.push_back ({ "bypass plugin on/off (ch0 slot 0)", [&] { auto& b = r0.getSlot (0).bypassed; b = ! b.load(); }, true });
            edits.push_back ({ "bypass rack on/off (ch0)", [&] { r0.bypassed = ! r0.bypassed.load(); }, true });
            edits.push_back ({ "scene recall A/B", [&] { static int k = 0; session->recallScene ((k++) % 2); }, true });
            edits.push_back ({ "mute / unmute (ch1, 10 ms fade)", [&] { r1.muted = ! r1.muted.load(); }, true });
            edits.push_back ({ "fader move (ch0, +-3 dB in 10 steps)", [&] { for (int i = 0; i < 10; ++i) { r0.gainDb = (i % 2 ? -3.0f : 0.0f); pump (10); } }, true });
            edits.push_back ({ "graph rebuild + undo snapshot", [&] { engine->rebuildRouting(); session->markDirty(); }, false });
            edits.push_back ({ "replace plugin VST3 <-> AU (ch0 slot 0)", [&] { static bool au = false; au = ! au; session->loadPlugin (r0, 0, au ? dAu : dVst3); settle(); pump (1500); }, true });   // last: a new De-Feedback keeps adapting for a while

            say ("\n  buffer " + juce::String (bs) + " samples:");
            say ("  edit                                         edits  clicks  steps  gaps  nan  denorm  worst d2/avg");
            for (auto& e : edits)
            {
                if (onlyEdit.isNotEmpty() && ! e.name.contains (onlyEdit) && ! e.name.startsWith ("control")) continue;
                const bool control = e.name.startsWith ("control");
                const int reps = control ? (quick ? 6 : 16) : (quick ? 3 : 8);
                int clicks = 0, steps = 0, gaps = 0, nans = 0, dn = 0, ch2clicks = 0, small = 0; double worst = 0;
                for (int r = 0; r < reps; ++r)
                {
                    pump (700);
                    for (auto& d : det) { d.count.store (0); d.worstRatio = 0; d.clickLimit = e.name.startsWith ("replace") ? 0.03 : 0.01; }   // replacing a plugin is a hard swap of two different instances: judged at -30 dBFS
                    for (int c = 0; c < 3; ++c) editAt[c] = det[c].sample;
                    e.go();
                    pump (900);
                    for (int c = 0; c < 3; ++c)    // ch0 and ch1 are judged; ch2 (the duplicated rack: copies sum on its output, a step is expected) is only counted
                    {
                        const int n = det[c].count.load();
                        if (c == 2) { for (int i = 0; i < n; ++i) ch2clicks += det[c].events[(size_t) i].kind == 0 ? 1 : 0; continue; }
                        for (int i = 0; i < n; ++i)
                        {
                            const auto& ev = det[c].events[(size_t) i];
                            if (ev.kind == 0) { ++clicks; if (clicks <= 6) say ("      click: " + e.name + " ch" + juce::String (c) + " +" + juce::String ((double) ((juce::int64) ev.at - (juce::int64) editAt[c]) / 48.0, 1) + " ms, " + fix (ev.val, 0) + "x d2, jump " + fix (ev.jumpDb, 1) + " dBFS"); } else if (ev.kind == 1 && ! e.levelStepExpected) { ++steps; if (steps <= 4) say ("      step: " + e.name + " ch" + juce::String (c) + " +" + juce::String ((double) ((juce::int64) ev.at - (juce::int64) editAt[c]) / 48.0, 0) + " ms, " + fix (ev.val, 1) + " dB"); } else if (ev.kind == 2 && ! e.levelStepExpected) ++gaps; else if (ev.kind == 3) ++nans; else if (ev.kind == 4) ++dn; else if (ev.kind == 5) ++small;
                        }
                        worst = std::max (worst, det[c].worstRatio);
                    }
                }
                say ("  " + e.name.paddedRight (' ', 44) + juce::String (reps).paddedLeft (' ', 5) + juce::String (clicks).paddedLeft (' ', 8) + juce::String (steps).paddedLeft (' ', 7)
                     + juce::String (gaps).paddedLeft (' ', 6) + juce::String (nans).paddedLeft (' ', 5) + juce::String (dn).paddedLeft (' ', 8) + fix (worst, 1).paddedLeft (' ', 12));
                if (small > 0) say ("      (info) " + juce::String (small) + " small discontinuity(ies) (under 25x or below -40 dBFS = 20 dB under the signal), not counted");
                if (e.name.startsWith ("duplicate") || e.name.startsWith ("delete")) say ("      (info) ch2, the output the copy sums into: " + juce::String (ch2clicks) + " click(s) in " + juce::String (reps) + " edits");
                if (control) baseSteps = steps;
                const int allowed = control ? 1000 : (int) std::ceil ((double) baseSteps * reps / (quick ? 6.0 : 16.0)) + 1;   // level steps: no more than the control's rate (DF adapts on this noise)
                check (clicks == 0 && steps <= allowed && gaps == 0 && nans == 0, "buffer " + juce::String (bs) + ", " + e.name + ": no click, no level step beyond the control, no gap, no NaN");
            }
            const auto late = engine->dropouts.getTotal();
            say ("  callbacks late/skipped/silent during the run: " + juce::String ((int) late));
            stop = true;
            io.stopThread (2000);
        }
    }

    //==========================================================================
    // C helpers
    /** Loop gain (dB) at which the loop starts to ring: every grid point (2 dB) is run (in parallel); the answer is the LOWEST one that rings
        (speech and hop timing make the onset random, so a quiet point above a ringing one does not count). */
    struct Gbf { double gbf = 99.0; bool bracketed = false; };

    Gbf findGbf (Spec base, double lo, double hi, double step)
    {
        Gbf r;
        std::vector<Spec> specs; std::vector<double> gs;
        for (double g = lo; g <= hi + 1e-9; g += step) { Spec s = base; s["scen"] = "loop"; s["g"] = juce::String (g, 1); s["secs"] = "12"; specs.push_back (s); gs.push_back (g); }
        auto res = runMany (specs);
        r.gbf = hi + step;
        auto rings = [&] (int i) { return i >= 0 && i < (int) res.size() && res[(size_t) i].ok && num (res[(size_t) i], "howl") > 0.5; };
        for (int i = 0; i < (int) res.size(); ++i)   // a point rings when at least two of (it, the one below, the one above) ring: one odd trial does not decide
            if ((rings (i - 1) ? 1 : 0) + (rings (i) ? 1 : 0) + (rings (i + 1) ? 1 : 0) >= 2 && rings (i)) { r.gbf = gs[(size_t) i]; r.bracketed = true; break; }
        return r;
    }

    static double median (std::vector<double> v) { if (v.empty()) return 0.0; std::sort (v.begin(), v.end()); return v.size() % 2 ? v[v.size() / 2] : 0.5 * (v[v.size() / 2 - 1] + v[v.size() / 2]); }
    std::vector<int> seeds() const { return quick ? std::vector<int> { 1, 2 } : std::vector<int> { 1, 2, 3 }; }
    static juce::String list (const std::vector<double>& v) { juce::String t; for (auto x : v) t << (t.isEmpty() ? "" : " ") << fix (x, 0); return t; }

    void plotSeries (const juce::File& file, const juce::String& title, const juce::String& xl, const juce::String& yl,
                     const std::vector<std::pair<juce::String, std::pair<std::vector<float>, std::vector<float>>>>& series,
                     double x0, double x1, double y0, double y1, bool logX)
    {
        const int W = 900, H = 500, L = 70, R = 20, T = 40, Bm = 55;
        juce::Image img (juce::Image::RGB, W, H, true);
        juce::Graphics g (img);
        g.fillAll (juce::Colour (0xff101418));
        g.setColour (juce::Colours::white); g.setFont (15.0f); g.drawText (title, L, 8, W - L, 24, juce::Justification::left);
        auto px = [&] (double x) { return (float) (L + (logX ? (std::log10 (x) - std::log10 (x0)) / (std::log10 (x1) - std::log10 (x0)) : (x - x0) / (x1 - x0)) * (W - L - R)); };
        auto py = [&] (double y) { return (float) (T + (1.0 - (y - y0) / (y1 - y0)) * (H - T - Bm)); };
        g.setFont (11.0f);
        for (double y = std::ceil (y0 / 10) * 10; y <= y1; y += 10) { g.setColour (juce::Colour (0xff2a323b)); g.drawHorizontalLine ((int) py (y), (float) L, (float) (W - R)); g.setColour (juce::Colours::grey); g.drawText (juce::String ((int) y), 4, (int) py (y) - 7, L - 8, 14, juce::Justification::right); }
        if (logX) for (double x : { 100, 200, 500, 1000, 2000, 5000, 10000 }) { if (x < x0 || x > x1) continue; g.setColour (juce::Colour (0xff2a323b)); g.drawVerticalLine ((int) px (x), (float) T, (float) (H - Bm)); g.setColour (juce::Colours::grey); g.drawText (juce::String ((int) x), (int) px (x) - 20, H - Bm + 4, 40, 14, juce::Justification::centred); }
        else for (double x = x0; x <= x1 + 1e-9; x += (x1 - x0) / 10) { g.setColour (juce::Colours::grey); g.drawText (juce::String (x, 1), (int) px (x) - 20, H - Bm + 4, 40, 14, juce::Justification::centred); }
        g.setColour (juce::Colours::grey); g.drawText (xl, L, H - 22, W - L, 16, juce::Justification::centred); g.drawText (yl, 4, T - 22, 200, 14, juce::Justification::left);
        const juce::Colour cols[] { juce::Colour (0xffff6b6b), juce::Colour (0xff4ecdc4), juce::Colour (0xffffe66d), juce::Colour (0xffa29bfe), juce::Colour (0xff95e06c) };
        int ci = 0, ly = 30;
        for (auto& se : series)
        {
            juce::Path p; bool first = true;
            for (size_t i = 0; i < se.second.first.size(); ++i)
            {
                const double x = se.second.first[i], y = juce::jlimit (y0, y1, (double) se.second.second[i]);
                if (x < x0 || x > x1) continue;
                if (first) { p.startNewSubPath (px (x), py (y)); first = false; } else p.lineTo (px (x), py (y));
            }
            g.setColour (cols[ci % 5]); g.strokePath (p, juce::PathStrokeType (1.4f));
            g.drawText (se.first, W - 330, ly, 320, 14, juce::Justification::right); ly += 15; ++ci;
        }
        file.getParentDirectory().createDirectory();
        file.deleteFile();
        juce::FileOutputStream os (file);
        if (os.openedOk()) juce::PNGImageFormat().writeImageToStream (img, os);
    }

    static std::pair<std::vector<float>, std::vector<float>> readCsv (const juce::File& f)
    {
        std::pair<std::vector<float>, std::vector<float>> r;
        auto lines = juce::StringArray::fromLines (f.loadFileAsString());
        for (int i = 1; i < lines.size(); ++i) { auto t = juce::StringArray::fromTokens (lines[i], ",", ""); if (t.size() == 2) { r.first.push_back (t[0].getFloatValue()); r.second.push_back (t[1].getFloatValue()); } }
        return r;
    }

    //==========================================================================
    // C - feedback loop
    void c()
    {
        say ("\n=== C feedback loop: mic -> rack -> loudspeaker -> synthetic room -> mic (all in memory) ===");
        say ("  loop gain 0 dB = the room's biggest spectral peak at unity: a loop with nothing in it rings at about 0 dB. Margin = how many dB more the loop takes before it rings.");
        say ("  every number is the lowest loop gain (2 dB grid) that rings (majority of 3 neighbouring grid points); one value per seed (each seed = another room, another stretch of speech); margin = vs the empty rack of the same seed, median of the seeds");
        auto csvDir = outDir.getChildFile ("c");
        csvDir.createDirectory();

        struct Cfg { juce::String name, chain, host; int mics; };
        const std::vector<Cfg> cfgs {
            { "none (empty rack)",              "none",   "app",   1 },
            { "DF VST3 in StageRack",           "vst3",   "app",   1 },
            { "DF AU in StageRack",             "au",     "app",   1 },
            { "DF VST3 alone (bare host)",      "vst3",   "alone", 1 },
            { "DF AU alone (bare host)",        "au",     "alone", 1 },
            { "2x DF VST3 in series, StageRack","vst3x2", "app",   1 },
            { "none, 2 mics",                   "none",   "app",   2 },
            { "2 mics in parallel, DF VST3, StageRack", "vst3", "app", 2 },
            { "2 mics in parallel, DF VST3, alone",     "vst3", "alone", 2 },
        };
        for (const juce::String room : quick ? std::vector<juce::String> { "long" } : std::vector<juce::String> { "long", "short" })
        {
            say ("\n  room: " + room + (room == "long" ? " (RT60 0.8 s)" : " (RT60 0.25 s)") + "   rings at (dB), seeds " + list ([&] { std::vector<double> v; for (int x : (room == "short" ? std::vector<int> { 1, 2 } : seeds())) v.push_back (x); return v; }()));
            std::map<juce::String, std::vector<double>> gbf;
            const bool shortRoom = room == "short";   // the short room: the main comparison only, 2 seeds
            for (auto& cfg : cfgs)
                if (! shortRoom || cfg.name == "none (empty rack)" || cfg.name == "DF VST3 in StageRack" || cfg.name == "DF VST3 alone (bare host)" || cfg.name == "DF AU in StageRack")
                for (int seed : shortRoom ? std::vector<int> { 1, 2 } : seeds())
                {
                    const bool none = cfg.chain == "none";
                    Spec base = spec ({ { "chain", cfg.chain }, { "host", cfg.host }, { "room", room }, { "mics", juce::String (cfg.mics) }, { "seed", juce::String (seed) } });
                    gbf[cfg.name].push_back (findGbf (base, none ? -10.0 : 4.0, none ? 6.0 : 28.0, 2.0).gbf);
                }
            std::map<juce::String, double> margin;
            for (auto& cfg : cfgs)
            {
                if (gbf[cfg.name].empty()) continue;
                const auto& refv = gbf[cfg.mics == 2 ? "none, 2 mics" : "none (empty rack)"];
                std::vector<double> m;
                for (size_t i = 0; i < gbf[cfg.name].size(); ++i) m.push_back (gbf[cfg.name][i] - refv[i]);
                margin[cfg.name] = median (m);
                say ("    " + cfg.name.paddedRight (' ', 44) + list (gbf[cfg.name]).paddedRight (' ', 14) + (cfg.chain == "none" ? juce::String() : "margin " + juce::String (margin[cfg.name] >= 0 ? "+" : "") + fix (margin[cfg.name], 1) + " dB (per seed: " + list (m) + ")"));
            }
            for (const juce::String fmt : shortRoom ? std::vector<juce::String> { "vst3" } : std::vector<juce::String> { "vst3", "au" })
            {
                const juce::String nm = fmt == "vst3" ? "DF VST3" : "DF AU";
                check (margin[nm + " in StageRack"] >= margin[nm + " alone (bare host)"] - 3.0, room + ", " + fmt + ": margin in StageRack (" + fix (margin[nm + " in StageRack"], 1) + " dB) vs the plugin alone ("
                       + fix (margin[nm + " alone (bare host)"], 1) + " dB): not lower by more than 3 dB");
            }
            if (! shortRoom) check (margin["2 mics in parallel, DF VST3, StageRack"] >= margin["2 mics in parallel, DF VST3, alone"] - 3.0, room + ": two mics in parallel, in StageRack vs alone: not lower by more than 3 dB");
            check (margin["DF VST3 in StageRack"] >= 6.0, room + ": De-Feedback VST3 in StageRack gives at least 6 dB of margin (" + fix (margin["DF VST3 in StageRack"], 1) + ")");
        }

        // reaction to a whistle that starts (stable loop), and to a gain step that makes the loop ring
        say ("\n  whistle at the loop's own peak frequency (mic injection, -30 dBFS, starts at 2 s) in a stable loop (g = -3 dB), room long:");
        say ("  chain                                  first 10 ms   after 6 s   reduction   -6 dB in   -10 dB in   -15 dB in");
        std::vector<Spec> specs;
        for (auto& cfg : { std::make_pair ("none", "app"), std::make_pair ("vst3", "app"), std::make_pair ("vst3", "alone"), std::make_pair ("au", "app"), std::make_pair ("au", "alone") })
            specs.push_back (spec ({ { "scen", "whistle" }, { "chain", cfg.first }, { "host", cfg.second }, { "g", "-3" }, { "secs", "10" }, { "ton", "2" }, { "toff", "9" }, { "room", "long" },
                                     { "rec", csvDir.getChildFile (juce::String ("whistle-") + cfg.first + "-" + cfg.second).getFullPathName() } }));
        auto wres = runMany (specs);
        std::vector<std::pair<juce::String, std::pair<std::vector<float>, std::vector<float>>>> series;
        auto tfmt = [&] (double v) { return v < 0 ? juce::String ("never") : fix (v * 1000.0, 0) + " ms"; };
        for (auto& r : wres)
        {
            const auto name = r.spec["chain"] + " / " + r.spec["host"];
            say ("  " + name.paddedRight (' ', 38) + fix (num (r, "p0db")).paddedLeft (' ', 9) + fix (num (r, "pend_db")).paddedLeft (' ', 12) + fix (num (r, "reduction_db")).paddedLeft (' ', 12)
                 + tfmt (num (r, "t6_s")).paddedLeft (' ', 11) + tfmt (num (r, "t10_s")).paddedLeft (' ', 12) + tfmt (num (r, "t15_s")).paddedLeft (' ', 12));
            series.push_back ({ name, readCsv (csvDir.getChildFile ("whistle-" + r.spec["chain"] + "-" + r.spec["host"] + ".csv")) });
        }
        plotSeries (outDir.getChildFile ("whistle-reaction.png"), "Level of the whistle on the loudspeaker feed (dB), whistle starts at 2 s", "time (s)", "dBFS at the whistle frequency", series, 0, 10, -80, 0, false);
        double inApp = 0, alone = 0;
        for (auto& r : wres) if (r.spec["chain"] == "vst3") (r.spec["host"] == "app" ? inApp : alone) = num (r, "reduction_db");
        check (inApp >= 12.0, "whistle: De-Feedback VST3 in StageRack lowers the whistle by " + fix (inApp) + " dB (>= 12)");
        check (inApp >= alone - 3.0, "whistle: in StageRack (" + fix (inApp) + " dB) vs alone (" + fix (alone) + " dB): not lower by more than 3 dB");

        say ("\n  gain step (loop jumps from -8 dB to +4 dB at 4 s, speech, room long): does it ring, how loud, for how long");
        say ("  chain                                  rings   peak after step   seconds above -20 dBFS");
        specs.clear();
        for (auto& cfg : { std::make_pair ("none", "app"), std::make_pair ("vst3", "app"), std::make_pair ("vst3", "alone"), std::make_pair ("au", "app"), std::make_pair ("au", "alone") })
            specs.push_back (spec ({ { "scen", "step" }, { "chain", cfg.first }, { "host", cfg.second }, { "g", "4" }, { "glo", "-8" }, { "tstep", "4" }, { "secs", "14" }, { "room", "long" },
                                     { "rec", csvDir.getChildFile (juce::String ("step-") + cfg.first + "-" + cfg.second).getFullPathName() } }));
        auto sres = runMany (specs);
        for (auto& r : sres)
            say ("  " + (r.spec["chain"] + " / " + r.spec["host"]).paddedRight (' ', 38) + juce::String (num (r, "howl") > 0.5 ? "yes" : "no").paddedLeft (' ', 5) + fix (num (r, "post_peak_db")).paddedLeft (' ', 16) + fix (num (r, "post_loud_s"), 2).paddedLeft (' ', 22));
        for (auto& r : sres) if (r.spec["chain"] == "vst3" && r.spec["host"] == "app") check (num (r, "howl") < 0.5, "gain step: De-Feedback VST3 in StageRack keeps the loop from ringing (peak " + fix (num (r, "post_peak_db")) + " dBFS)");

        // speech artefacts: no feedback at all, what the chain does to the voice
        say ("\n  speech through the chain, no feedback (artefacts): level change, log-spectral distance 100 Hz-8 kHz, difference vs input");
        say ("  chain                                  level      LSD       difference    largest jump of the difference");
        specs.clear();
        for (auto& cfg : { std::make_pair ("none", "app"), std::make_pair ("vst3", "app"), std::make_pair ("vst3", "alone"), std::make_pair ("au", "app"), std::make_pair ("au", "alone") })
            specs.push_back (spec ({ { "scen", "open" }, { "chain", cfg.first }, { "host", cfg.second }, { "secs", "14" }, { "room", "long" },
                                     { "rec", csvDir.getChildFile (juce::String ("speech-") + cfg.first + "-" + cfg.second).getFullPathName() } }));
        auto ores = runMany (specs);
        for (auto& r : ores)
            say ("  " + (r.spec["chain"] + " / " + r.spec["host"]).paddedRight (' ', 38) + (fix (num (r, "level_db"), 2) + " dB").paddedLeft (' ', 9) + (fix (num (r, "lsd_db"), 2) + " dB").paddedLeft (' ', 9)
                 + (fix (num (r, "diff_db"), 1) + " dB").paddedLeft (' ', 13) + (fix (num (r, "diff_maxjump_db"), 1) + " dBFS").paddedLeft (' ', 16));
        double lsdApp = 0, lsdAlone = 0;
        for (auto& r : ores)
        {
            if (r.spec["chain"] == "none") check (num (r, "diff_db") <= -90.0, "empty rack leaves the speech untouched (difference " + fix (num (r, "diff_db")) + " dB re input)");
            if (r.spec["chain"] == "vst3") (r.spec["host"] == "app" ? lsdApp : lsdAlone) = num (r, "lsd_db");
        }
        check (lsdApp <= lsdAlone + 0.5, "speech: spectral change in StageRack (" + fix (lsdApp, 2) + " dB) not larger than the plugin alone (" + fix (lsdAlone, 2) + " dB) by more than 0.5 dB");

        // spectra before / after for the step case
        {
            std::vector<std::pair<juce::String, std::pair<std::vector<float>, std::vector<float>>>> sp;
            for (auto& tag : { std::make_pair ("none-app", "empty rack"), std::make_pair ("vst3-app", "DF VST3 in StageRack"), std::make_pair ("vst3-alone", "DF VST3 alone") })
            {
                const auto w = readWavMono (csvDir.getChildFile (juce::String ("step-") + tag.first + "-out.wav"));
                if (w.empty()) continue;
                const auto spc = averageSpectrumDb (w, (size_t) (9.0 * kSr), w.size());
                std::vector<float> xs, ys;
                for (size_t k = 4; k < spc.size(); ++k) { xs.push_back ((float) (k * kSr / 8192.0)); ys.push_back (spc[k]); }
                sp.push_back ({ tag.second, { xs, ys } });
            }
            plotSeries (outDir.getChildFile ("spectrum-after-step.png"), "Loudspeaker feed spectrum 9-14 s after the loop gain step (dB)", "Hz", "dBFS per bin", sp, 100, 10000, -140, 0, true);
        }
        say ("  files: " + outDir.getFullPathName() + " (whistle-reaction.png, spectrum-after-step.png, c/*.wav, c/*.csv)");
    }
};

inline int run (const juce::StringArray& args)
{
    if (args.contains ("--aq-worker")) return runWorker (args);
    Battery b (args);
    return b.run();
}

} // namespace stagerack::aq
