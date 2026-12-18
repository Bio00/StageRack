#pragma once

#include <JuceHeader.h>
#include <mach/mach.h>
#include <mach/thread_info.h>
#include <algorithm>
#include <cmath>

namespace stagerack::perf
{

//==============================================================================
// CPU time per thread of this process (the same data as the benchmark's --threads)
struct ThreadSample { juce::uint64 id = 0; juce::String name; int pri = 0; double cpuSec = 0; };

inline std::vector<ThreadSample> sampleThreads()
{
    std::vector<ThreadSample> out;
    thread_act_array_t list = nullptr;
    mach_msg_type_number_t count = 0;

    if (task_threads (mach_task_self(), &list, &count) != KERN_SUCCESS)
        return out;

    for (mach_msg_type_number_t i = 0; i < count; ++i)
    {
        thread_extended_info_data_t info {};
        mach_msg_type_number_t n = THREAD_EXTENDED_INFO_COUNT;
        thread_identifier_info_data_t ident {};
        mach_msg_type_number_t m = THREAD_IDENTIFIER_INFO_COUNT;

        if (thread_info (list[i], THREAD_EXTENDED_INFO, (thread_info_t) &info, &n) == KERN_SUCCESS
            && thread_info (list[i], THREAD_IDENTIFIER_INFO, (thread_info_t) &ident, &m) == KERN_SUCCESS)
        {
            ThreadSample s;
            s.id = ident.thread_id;
            s.name = juce::String::fromUTF8 (info.pth_name);
            s.pri = info.pth_priority;
            s.cpuSec = (double) (info.pth_user_time + info.pth_system_time) * 1.0e-9;
            out.push_back (std::move (s));
        }

        mach_port_deallocate (mach_task_self(), list[i]);
    }

    vm_deallocate (mach_task_self(), (vm_address_t) list, count * sizeof (thread_act_t));
    return out;
}

struct ThreadLoad { juce::String name; int pri = 0; double cpuPct = 0; };   // % of one core over the window

inline std::vector<ThreadLoad> threadLoads (const std::vector<ThreadSample>& a, const std::vector<ThreadSample>& b,
                                            double wallSec, double minPct = 0.5)
{
    std::vector<ThreadLoad> out;

    for (auto& e : b)
    {
        double before = 0;
        for (auto& s : a)
            if (s.id == e.id) { before = s.cpuSec; break; }

        const auto pct = (e.cpuSec - before) / juce::jmax (1.0e-3, wallSec) * 100.0;

        if (pct >= minPct)
            out.push_back ({ e.name.isEmpty() ? juce::String ("(unnamed)") : e.name, e.pri, pct });
    }

    std::sort (out.begin(), out.end(), [] (const ThreadLoad& x, const ThreadLoad& y) { return x.cpuPct > y.cpuPct; });
    return out;
}

//==============================================================================
struct Thresholds
{
    double worstWarnPct = 70.0;   // worst callback above this share of the budget: "at the limit"
    double p99WarnPct = 50.0;     // 99th percentile above this share: "at the limit"
    int lateTolerated = 0;        // callbacks over budget tolerated before "not enough"
};

enum class Verdict { ok, limit, insufficient, failed };

inline const char* verdictName (Verdict v)
{
    switch (v) { case Verdict::ok: return "OK"; case Verdict::limit: return "AT THE LIMIT"; case Verdict::insufficient: return "NOT ENOUGH"; case Verdict::failed: break; }
    return "FAILED";
}

struct RackLoad { juce::String name; double avgMs = 0; };

struct Result
{
    juce::String kind = "session";     // "session" (the open session) or "synthetic" (N racks x a plugin, child process)
    juce::int64 whenMs = 0;
    juce::String device, plugin, error, source;
    double sampleRate = 0, budgetMs = 0, seconds = 0;
    int bufferSamples = 0, racks = 0, perRack = 1, workers = 0;
    bool workgroup = false, realInputs = false;
    int callbacks = 0;
    double avgMs = 0, p50Ms = 0, p99Ms = 0, worstMs = 0;
    int late = 0;                     // callbacks over the budget (measured by the test)
    int engineLate = 0, skipped = 0, silent = 0;   // the engine's own counters during the run (skipped = periods CoreAudio did not call us)
    std::vector<int> hist;            // histogram of the callback times, 0..150% of the budget
    std::vector<ThreadLoad> threads;
    std::vector<RackLoad> topRacks;
    Verdict verdict = Verdict::failed;
    juce::String advice;
    Thresholds thresholds;

    double loadPct() const noexcept   { return budgetMs > 0 ? avgMs / budgetMs * 100.0 : 0.0; }
    double worstPct() const noexcept  { return budgetMs > 0 ? worstMs / budgetMs * 100.0 : 0.0; }
    double p99Pct() const noexcept    { return budgetMs > 0 ? p99Ms / budgetMs * 100.0 : 0.0; }
    double marginPct() const noexcept { return 100.0 - worstPct(); }
    double cpuTotalPct() const noexcept { double t = 0; for (auto& x : threads) t += x.cpuPct; return t; }
};

constexpr int histBins = 30;   // 5% of the budget each: 0-150%

/** Fills the timing fields from per-callback times in ms (the first `skip` are warm-up). */
inline void computeStats (Result& r, const std::vector<float>& times, size_t skip)
{
    r.hist.assign ((size_t) histBins, 0);
    std::vector<float> v;

    if (times.size() > skip)
        v.assign (times.begin() + (long) skip, times.end());

    r.callbacks = (int) v.size();
    r.late = 0;

    if (v.empty())
        return;

    double sum = 0;

    for (auto t : v)
    {
        sum += t;
        r.late += t > r.budgetMs ? 1 : 0;
        const auto b = juce::jlimit (0, histBins - 1, (int) (t / juce::jmax (1.0e-6, r.budgetMs) * 100.0 / 5.0));
        ++r.hist[(size_t) b];
    }

    std::sort (v.begin(), v.end());
    r.avgMs = sum / (double) v.size();
    r.p50Ms = v[v.size() / 2];
    r.p99Ms = v[(size_t) (0.99 * (double) (v.size() - 1))];
    r.worstMs = v.back();
}

/** Smallest power-of-two buffer where `worstMs` is at most `targetPct` of the budget. */
inline int suggestBuffer (double worstMs, double sampleRate, double targetPct)
{
    const auto needSamples = worstMs / (targetPct / 100.0) * sampleRate / 1000.0;
    int b = 16;
    while (b < needSamples && b < 4096)
        b *= 2;
    return b;
}

/** The verdict and the sentence that says what to do. */
inline void judge (Result& r, const Thresholds& t)
{
    r.thresholds = t;

    if (r.callbacks < 50 || r.budgetMs <= 0)
    {
        r.verdict = Verdict::failed;
        r.advice = r.error.isNotEmpty() ? r.error : juce::String ("Too few callbacks measured: the device did not run during the test.");
        return;
    }

    const auto heaviest = r.topRacks.empty() ? juce::String() : (" The heaviest rack is \"" + r.topRacks.front().name + "\".");
    const auto suggest = suggestBuffer (r.worstMs, r.sampleRate, t.worstWarnPct);
    const bool bigger = suggest > r.bufferSamples;
    const auto latencyNote = [&] { return bigger ? (" A buffer of " + juce::String (suggest) + " samples ("
                                                    + juce::String (suggest / r.sampleRate * 1000.0, 1) + " ms) would have enough margin, at the cost of latency.") : juce::String(); };

    if (r.late > t.lateTolerated || r.skipped > 0)
    {
        r.verdict = Verdict::insufficient;
        r.advice = juce::String (r.late) + " of " + juce::String (r.callbacks) + " callbacks took longer than the buffer ("
                   + juce::String (r.budgetMs, 2) + " ms); the worst took " + juce::String (r.worstMs, 2) + " ms. "
                   + "This setup would drop out live: raise the buffer, or use fewer racks or lighter plugins." + heaviest + latencyNote();

        if (r.skipped > 0)
            r.advice << " CoreAudio also skipped " << juce::String (r.skipped) << " periods: close other apps using the interface.";
    }
    else if (r.worstPct() > t.worstWarnPct || r.p99Pct() > t.p99WarnPct)
    {
        r.verdict = Verdict::limit;
        r.advice = "No callback was late, but the margin is thin: the worst took " + juce::String (r.worstPct(), 0) + "% of the buffer"
                   + " (99th percentile " + juce::String (r.p99Pct(), 0) + "%). A busier moment or another app could cause a dropout. "
                   + "Add margin with a larger buffer or fewer racks." + heaviest + latencyNote();
    }
    else
    {
        r.verdict = Verdict::ok;
        r.advice = "Comfortable: the worst callback took " + juce::String (r.worstPct(), 0) + "% of the buffer, so " + juce::String (r.marginPct(), 0)
                   + "% of the time is spare. You could add racks or try a smaller buffer.";
    }
}

//==============================================================================
// Text and JSON
inline juce::String formatTime (juce::int64 ms)
{
    return juce::Time (ms).formatted ("%Y-%m-%d %H:%M:%S");
}

inline juce::String toText (const Result& r)
{
    juce::String s;
    s << "StageRack performance test - " << formatTime (r.whenMs) << "\n";
    s << "Verdict: " << verdictName (r.verdict) << "\n" << r.advice << "\n\n";
    s << "Source: " << (r.source.isNotEmpty() ? r.source : r.kind) << "\n";
    if (r.plugin.isNotEmpty())
        s << "Plugin: " << r.plugin << " (" << r.racks << " racks x " << r.perRack << ")\n";
    else
        s << "Racks: " << r.racks << "\n";
    s << "Device: " << r.device << ", " << r.bufferSamples << " samples @ " << juce::String (r.sampleRate, 0) << " Hz (budget "
      << juce::String (r.budgetMs, 3) << " ms), " << juce::String (r.seconds, 0) << " s, inputs: " << (r.realInputs ? "real" : "test noise") << "\n";
    s << "Callbacks: " << r.callbacks << "\n";
    s << "Time: avg " << juce::String (r.avgMs, 3) << " ms (" << juce::String (r.loadPct(), 1) << "%), median " << juce::String (r.p50Ms, 3)
      << " ms, p99 " << juce::String (r.p99Ms, 3) << " ms, worst " << juce::String (r.worstMs, 3) << " ms (" << juce::String (r.worstPct(), 0) << "% of budget)\n";
    s << "Over budget: " << r.late << ", margin " << juce::String (r.marginPct(), 0) << "%";
    if (r.kind == "session")
        s << ", engine counters: late " << r.engineLate << ", skipped periods " << r.skipped << ", silent blocks " << r.silent;
    s << "\nWorkers: " << r.workers << ", workgroup: " << (r.workgroup ? "yes" : "no") << "\n";
    if (! r.topRacks.empty())
    {
        s << "Heaviest racks:";
        for (auto& k : r.topRacks) s << "  " << k.name << " " << juce::String (k.avgMs, 3) << " ms;";
        s << "\n";
    }
    if (! r.threads.empty())
    {
        s << "CPU per thread (% of a core):\n";
        for (auto& t : r.threads) s << "  " << juce::String (t.cpuPct, 1).paddedLeft (' ', 6) << "%  pri " << t.pri << "  " << t.name << "\n";
        s << "  total " << juce::String (r.cpuTotalPct(), 0) << "% of a core\n";
    }
    s << "Thresholds: worst > " << juce::String (r.thresholds.worstWarnPct, 0) << "% or p99 > " << juce::String (r.thresholds.p99WarnPct, 0)
      << "% = at the limit; more than " << r.thresholds.lateTolerated << " late = not enough\n";
    return s;
}

inline juce::var toVar (const Result& r)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("type", "performance");
    o->setProperty ("kind", r.kind);
    o->setProperty ("when", juce::Time (r.whenMs).toISO8601 (true));
    o->setProperty ("whenMs", r.whenMs);
    o->setProperty ("source", r.source);
    o->setProperty ("device", r.device);
    o->setProperty ("plugin", r.plugin);
    o->setProperty ("sampleRate", r.sampleRate);
    o->setProperty ("bufferSamples", r.bufferSamples);
    o->setProperty ("budgetMs", r.budgetMs);
    o->setProperty ("seconds", r.seconds);
    o->setProperty ("racks", r.racks);
    o->setProperty ("perRack", r.perRack);
    o->setProperty ("workers", r.workers);
    o->setProperty ("workgroup", r.workgroup);
    o->setProperty ("realInputs", r.realInputs);
    o->setProperty ("callbacks", r.callbacks);
    o->setProperty ("avgMs", r.avgMs);
    o->setProperty ("p50Ms", r.p50Ms);
    o->setProperty ("p99Ms", r.p99Ms);
    o->setProperty ("worstMs", r.worstMs);
    o->setProperty ("late", r.late);
    o->setProperty ("engineLate", r.engineLate);
    o->setProperty ("skipped", r.skipped);
    o->setProperty ("silent", r.silent);
    o->setProperty ("loadPct", r.loadPct());
    o->setProperty ("worstPct", r.worstPct());
    o->setProperty ("marginPct", r.marginPct());
    o->setProperty ("verdict", verdictName (r.verdict));
    o->setProperty ("advice", r.advice);
    o->setProperty ("error", r.error);

    juce::Array<juce::var> h;
    for (auto n : r.hist) h.add (n);
    o->setProperty ("histogram5pct", h);

    juce::Array<juce::var> th;
    for (auto& t : r.threads)
    {
        auto* e = new juce::DynamicObject();
        e->setProperty ("name", t.name);
        e->setProperty ("pri", t.pri);
        e->setProperty ("cpuPct", t.cpuPct);
        th.add (juce::var (e));
    }
    o->setProperty ("threads", th);

    juce::Array<juce::var> tr;
    for (auto& t : r.topRacks)
    {
        auto* e = new juce::DynamicObject();
        e->setProperty ("name", t.name);
        e->setProperty ("avgMs", t.avgMs);
        tr.add (juce::var (e));
    }
    o->setProperty ("topRacks", tr);

    auto* th2 = new juce::DynamicObject();
    th2->setProperty ("worstWarnPct", r.thresholds.worstWarnPct);
    th2->setProperty ("p99WarnPct", r.thresholds.p99WarnPct);
    th2->setProperty ("lateTolerated", r.thresholds.lateTolerated);
    o->setProperty ("thresholds", juce::var (th2));
    return juce::var (o);
}

inline Result fromVar (const juce::var& v)
{
    Result r;
    r.kind = v.getProperty ("kind", "session").toString();
    r.whenMs = (juce::int64) v.getProperty ("whenMs", 0);
    r.source = v.getProperty ("source", {}).toString();
    r.device = v.getProperty ("device", {}).toString();
    r.plugin = v.getProperty ("plugin", {}).toString();
    r.sampleRate = v.getProperty ("sampleRate", 0);
    r.bufferSamples = v.getProperty ("bufferSamples", 0);
    r.budgetMs = v.getProperty ("budgetMs", 0);
    r.seconds = v.getProperty ("seconds", 0);
    r.racks = v.getProperty ("racks", 0);
    r.perRack = v.getProperty ("perRack", 1);
    r.workers = v.getProperty ("workers", 0);
    r.workgroup = v.getProperty ("workgroup", false);
    r.realInputs = v.getProperty ("realInputs", false);
    r.callbacks = v.getProperty ("callbacks", 0);
    r.avgMs = v.getProperty ("avgMs", 0);
    r.p50Ms = v.getProperty ("p50Ms", 0);
    r.p99Ms = v.getProperty ("p99Ms", 0);
    r.worstMs = v.getProperty ("worstMs", 0);
    r.late = v.getProperty ("late", 0);
    r.engineLate = v.getProperty ("engineLate", 0);
    r.skipped = v.getProperty ("skipped", 0);
    r.silent = v.getProperty ("silent", 0);
    r.advice = v.getProperty ("advice", {}).toString();
    r.error = v.getProperty ("error", {}).toString();
    const auto vn = v.getProperty ("verdict", "FAILED").toString();
    r.verdict = vn == "OK" ? Verdict::ok : vn == "AT THE LIMIT" ? Verdict::limit : vn == "NOT ENOUGH" ? Verdict::insufficient : Verdict::failed;

    if (auto* h = v.getProperty ("histogram5pct", {}).getArray())
        for (auto& n : *h) r.hist.push_back ((int) n);
    if (auto* th = v.getProperty ("threads", {}).getArray())
        for (auto& t : *th) r.threads.push_back ({ t.getProperty ("name", {}).toString(), (int) t.getProperty ("pri", 0), (double) t.getProperty ("cpuPct", 0) });
    if (auto* tr = v.getProperty ("topRacks", {}).getArray())
        for (auto& t : *tr) r.topRacks.push_back ({ t.getProperty ("name", {}).toString(), (double) t.getProperty ("avgMs", 0) });

    const auto th2 = v.getProperty ("thresholds", {});
    r.thresholds.worstWarnPct = th2.getProperty ("worstWarnPct", 70.0);
    r.thresholds.p99WarnPct = th2.getProperty ("p99WarnPct", 50.0);
    r.thresholds.lateTolerated = th2.getProperty ("lateTolerated", 0);
    return r;
}

//==============================================================================
// Latency
struct LatencyResult
{
    juce::int64 whenMs = 0;
    juce::String device, signal, rackName, error, loopOut, loopIn;
    double sampleRate = 0;
    int bufferSamples = 0, reps = 0;
    int deviceInLatency = 0, deviceOutLatency = 0;   // reported by the driver
    bool loopMeasured = false;
    int loopMedian = 0, loopMin = 0, loopMax = 0;    // round trip out -> cable -> in, samples
    double loopConfidence = 0;                       // peak / noise of the correlation
    bool rackMeasured = false;
    int rackMedian = 0, rackMin = 0, rackMax = 0;    // inside the engine, in -> out of one rack, samples
    int rackPluginLatency = 0, rackReportedTotal = 0;   // what the plugins / compensation report

    double ms (int samples) const noexcept { return sampleRate > 0 ? samples / sampleRate * 1000.0 : 0.0; }
    int totalSamples() const noexcept { return (loopMeasured ? loopMedian : 0) + (rackMeasured ? rackMedian : 0); }
    int remainder() const noexcept    { return loopMedian - deviceInLatency - deviceOutLatency; }
};

inline juce::String samplesMs (const LatencyResult& r, int samples)
{
    return juce::String (samples) + " smp = " + juce::String (r.ms (samples), 2) + " ms";
}

inline juce::String toText (const LatencyResult& r)
{
    juce::String s;
    s << "StageRack latency test - " << formatTime (r.whenMs) << "\n";

    if (r.error.isNotEmpty())
        return s << "FAILED: " << r.error << "\n";

    s << "Device: " << r.device << ", buffer " << r.bufferSamples << " samples @ " << juce::String (r.sampleRate, 0) << " Hz; signal: " << r.signal
      << ", " << r.reps << " repetitions\n";

    if (r.loopMeasured)
    {
        s << "Loopback (" << r.loopOut << " -> cable -> " << r.loopIn << "): " << samplesMs (r, r.loopMedian) << "  (min " << r.loopMin << ", max " << r.loopMax
          << ", confidence " << juce::String (r.loopConfidence, 0) << ")\n";
        s << "  reported by the driver: input " << samplesMs (r, r.deviceInLatency) << ", output " << samplesMs (r, r.deviceOutLatency)
          << "; buffer " << samplesMs (r, r.bufferSamples) << "\n";
        s << "  not explained by the driver's own figures: " << samplesMs (r, r.remainder()) << " ("
          << juce::String (r.bufferSamples > 0 ? (double) r.remainder() / r.bufferSamples : 0.0, 2) << " buffers)\n";
    }

    if (r.rackMeasured)
    {
        s << "Inside the engine (" << r.rackName << ", input -> output): " << samplesMs (r, r.rackMedian) << "  (min " << r.rackMin << ", max " << r.rackMax << ")\n";
        s << "  plugins report " << samplesMs (r, r.rackPluginLatency) << "; rack total with compensation " << samplesMs (r, r.rackReportedTotal) << "\n";
    }

    if (r.loopMeasured && r.rackMeasured)
        s << "Estimated input -> output of this rack on the live rig: " << samplesMs (r, r.totalSamples()) << "\n";

    return s;
}

inline juce::var toVar (const LatencyResult& r)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("type", "latency");
    o->setProperty ("when", juce::Time (r.whenMs).toISO8601 (true));
    o->setProperty ("whenMs", r.whenMs);
    o->setProperty ("device", r.device);
    o->setProperty ("signal", r.signal);
    o->setProperty ("rack", r.rackName);
    o->setProperty ("error", r.error);
    o->setProperty ("loopOut", r.loopOut);
    o->setProperty ("loopIn", r.loopIn);
    o->setProperty ("sampleRate", r.sampleRate);
    o->setProperty ("bufferSamples", r.bufferSamples);
    o->setProperty ("reps", r.reps);
    o->setProperty ("deviceInLatency", r.deviceInLatency);
    o->setProperty ("deviceOutLatency", r.deviceOutLatency);
    o->setProperty ("loopMeasured", r.loopMeasured);
    o->setProperty ("loopMedian", r.loopMedian);
    o->setProperty ("loopMin", r.loopMin);
    o->setProperty ("loopMax", r.loopMax);
    o->setProperty ("loopConfidence", r.loopConfidence);
    o->setProperty ("loopMs", r.ms (r.loopMedian));
    o->setProperty ("rackMeasured", r.rackMeasured);
    o->setProperty ("rackMedian", r.rackMedian);
    o->setProperty ("rackMin", r.rackMin);
    o->setProperty ("rackMax", r.rackMax);
    o->setProperty ("rackMs", r.ms (r.rackMedian));
    o->setProperty ("rackPluginLatency", r.rackPluginLatency);
    o->setProperty ("rackReportedTotal", r.rackReportedTotal);
    o->setProperty ("totalSamples", r.totalSamples());
    o->setProperty ("totalMs", r.ms (r.totalSamples()));
    return juce::var (o);
}

inline LatencyResult latencyFromVar (const juce::var& v)
{
    LatencyResult r;
    r.whenMs = (juce::int64) v.getProperty ("whenMs", 0);
    r.device = v.getProperty ("device", {}).toString();
    r.signal = v.getProperty ("signal", {}).toString();
    r.rackName = v.getProperty ("rack", {}).toString();
    r.error = v.getProperty ("error", {}).toString();
    r.loopOut = v.getProperty ("loopOut", {}).toString();
    r.loopIn = v.getProperty ("loopIn", {}).toString();
    r.sampleRate = v.getProperty ("sampleRate", 0);
    r.bufferSamples = v.getProperty ("bufferSamples", 0);
    r.reps = v.getProperty ("reps", 0);
    r.deviceInLatency = v.getProperty ("deviceInLatency", 0);
    r.deviceOutLatency = v.getProperty ("deviceOutLatency", 0);
    r.loopMeasured = v.getProperty ("loopMeasured", false);
    r.loopMedian = v.getProperty ("loopMedian", 0);
    r.loopMin = v.getProperty ("loopMin", 0);
    r.loopMax = v.getProperty ("loopMax", 0);
    r.loopConfidence = v.getProperty ("loopConfidence", 0);
    r.rackMeasured = v.getProperty ("rackMeasured", false);
    r.rackMedian = v.getProperty ("rackMedian", 0);
    r.rackMin = v.getProperty ("rackMin", 0);
    r.rackMax = v.getProperty ("rackMax", 0);
    r.rackPluginLatency = v.getProperty ("rackPluginLatency", 0);
    r.rackReportedTotal = v.getProperty ("rackReportedTotal", 0);
    return r;
}

//==============================================================================
// Latency signals and detection (also used by the self test)
enum class Signal { noise, sweep, click };

inline const char* signalName (Signal s) { return s == Signal::noise ? "noise burst" : s == Signal::sweep ? "log sweep" : "click"; }

/** The stimulus: noise = seeded white noise, sweep = log sweep 40 Hz - 18 kHz, click = one sample.
    Peak about 0.9 before the level is applied. */
inline std::vector<float> makeStimulus (Signal s, int length, int seed, double sampleRate)
{
    std::vector<float> x ((size_t) juce::jmax (1, s == Signal::click ? 1 : length), 0.0f);

    if (s == Signal::click)
    {
        x[0] = 0.9f;
        return x;
    }

    const auto n = (int) x.size();

    if (s == Signal::noise)
    {
        juce::Random rnd (seed);
        for (auto& v : x) v = (rnd.nextFloat() * 2.0f - 1.0f) * 0.9f;
    }
    else
    {
        const double f0 = 40.0, f1 = juce::jmin (18000.0, sampleRate * 0.45), T = n / sampleRate;
        const double k = std::log (f1 / f0), a = 2.0 * juce::MathConstants<double>::pi * f0 * T / k;
        for (int i = 0; i < n; ++i)
            x[(size_t) i] = (float) (0.9 * std::sin (a * (std::exp (k * (i / sampleRate) / T) - 1.0)));
    }

    const int fade = juce::jmin (64, n / 8);   // no click at the edges
    for (int i = 0; i < fade; ++i)
    {
        const auto g = (float) i / (float) fade;
        x[(size_t) i] *= g;
        x[(size_t) (n - 1 - i)] *= g;
    }

    return x;
}

/** Position (samples after the start of `rec`) where the stimulus is found, searching lags 0..maxLag.
    `confidence` = peak / mean absolute correlation: below about 8 there is no real signal. -1 = nothing. */
inline int findLag (const std::vector<float>& stimulus, const float* rec, int recLength, int maxLag, double& confidence)
{
    const int len = (int) stimulus.size();
    const int last = juce::jmin (maxLag, recLength - len);
    confidence = 0;

    if (last < 1)
        return -1;

    double best = 0, sumAbs = 0;
    int bestLag = -1;

    for (int lag = 0; lag <= last; ++lag)
    {
        float c = 0;
        const float* r = rec + lag;
        for (int i = 0; i < len; ++i)
            c += stimulus[(size_t) i] * r[i];

        const auto a = std::abs ((double) c);
        sumAbs += a;
        if (a > best) { best = a; bestLag = lag; }
    }

    const auto mean = sumAbs / (double) (last + 1);
    confidence = mean > 1.0e-12 ? best / mean : (best > 0 ? 1.0e6 : 0.0);
    return bestLag;
}

//==============================================================================
// History (one JSON file in the app's data folder) and reports
inline juce::File historyFile (const juce::File& dataDir) { return dataDir.getChildFile ("perf-history.json"); }

inline juce::Array<juce::var> loadHistory (const juce::File& dataDir)
{
    const auto v = juce::JSON::parse (historyFile (dataDir));
    if (auto* a = v.getArray())
        return *a;
    return {};
}

inline void saveHistory (const juce::File& dataDir, juce::Array<juce::var> entries, int keep = 200)
{
    while (entries.size() > keep)
        entries.remove (0);

    historyFile (dataDir).replaceWithText (juce::JSON::toString (juce::var (entries)));
}

inline juce::File defaultReportsFolder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("StageRack Reports");
}

/** Writes the report(s) of a result: format 0 = text, 1 = JSON, 2 = both. Returns the first file written. */
inline juce::File writeReport (const juce::File& folder, const juce::String& stem, const juce::String& text, const juce::var& json, int format)
{
    juce::File first;
    folder.createDirectory();

    if (format == 0 || format == 2)
    {
        first = folder.getNonexistentChildFile (stem, ".txt");
        first.replaceWithText (text);
    }

    if (format == 1 || format == 2)
    {
        auto f = folder.getNonexistentChildFile (stem, ".json");
        f.replaceWithText (juce::JSON::toString (json));
        if (first == juce::File()) first = f;
    }

    return first;
}

} // namespace stagerack::perf
