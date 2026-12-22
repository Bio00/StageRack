#include "PerfTest.h"
#include "SpawnedProcess.h"
#include <unistd.h>

namespace stagerack::perf
{

static std::atomic<bool> testBusy { false };

juce::String findOtherAudioApp()
{
    auto run = [] (const char* cols)
    {
        SpawnedProcess ps;
        return ps.start (juce::StringArray { "/bin/ps", "-axo", cols }) ? ps.readAllProcessOutput() : juce::String();
    };

    // comm= is the executable of each process (never its parent's command line, so wrappers such as lockf or
    // a shell that mentions the path are not taken for the app); args= only tells the flags of a StageRack child
    std::map<int, juce::String> args;
    for (auto& line : juce::StringArray::fromLines (run ("pid=,args=")))
    {
        const auto t = line.trim();
        args[t.upToFirstOccurrenceOf (" ", false, false).getIntValue()] = t.fromFirstOccurrenceOf (" ", false, false);
    }

    const auto self = (int) ::getpid();

    for (auto& line : juce::StringArray::fromLines (run ("pid=,comm=")))
    {
        const auto t = line.trim();
        const int pid = t.upToFirstOccurrenceOf (" ", false, false).getIntValue();
        const auto name = juce::File (t.fromFirstOccurrenceOf (" ", false, false).trim()).getFileName();

        if (pid == self || pid <= 0)
            continue;

        if (name == "StageRack")
        {
            const auto a = args[pid];

            if (a.contains ("--scan-plugin") || a.contains ("--probe-latency") || a.contains ("--coreaudio-probe") || a.contains ("--srk-sandbox"))
                continue;

            return a.contains ("--bench-device") ? "another StageRack benchmark" : "another StageRack";
        }

        for (auto* n : { "LiveProfessor" })
            if (name.startsWith (n))
                return n;
    }

    return {};
}

//==============================================================================
bool EngineSwap::engage (bool withProxy)
{
    auto& dm = engine.getDeviceManager();

    if (dm.getCurrentAudioDevice() == nullptr)
        return false;

    dm.removeAudioCallback (&engine);   // engine.audioDeviceStopped: the racks let go of their buffers
    engaged = true;

    if (withProxy && proxy != nullptr)
    {
        dm.addAudioCallback (proxy);   // proxy.audioDeviceAboutToStart runs here
        proxyAdded = true;
    }

    return true;
}

void EngineSwap::release()
{
    if (! engaged)
        return;

    auto& dm = engine.getDeviceManager();

    if (proxyAdded)
        dm.removeAudioCallback (proxy);

    dm.addAudioCallback (&engine);   // prepare + re-spread, as after any device restart
    engaged = proxyAdded = false;
}

//==============================================================================
// Performance test
//==============================================================================
struct PerfTestRunner::Proxy final : juce::AudioIODeviceCallback
{
    Proxy (AudioEngine& e, bool realIns, int seed, double noiseDb, int seconds, double warmup)
        : engine (e), realInputs (realIns), secondsTotal (seconds), warmupSec (warmup)
    {
        // a few noise buffers, shifted per channel; the length is a multiple of any block up to 65536
        constexpr int numBufs = 16;
        loopLen = 65536 * 3;
        noise.setSize (numBufs, loopLen + 8192);
        juce::Random rnd (seed);
        const auto g = (float) juce::Decibels::decibelsToGain (noiseDb);

        for (int b = 0; b < numBufs; ++b)
        {
            for (int i = 0; i < loopLen; ++i)
                noise.setSample (b, i, (rnd.nextFloat() * 2.0f - 1.0f) * g);
            for (int i = 0; i < 8192; ++i)                       // padding: a block never wraps
                noise.setSample (b, loopLen + i, noise.getSample (b, i));
        }
    }

    void audioDeviceAboutToStart (juce::AudioIODevice* d) override
    {
        period = d->getCurrentBufferSizeSamples() / d->getCurrentSampleRate() * 1000.0;
        sr = d->getCurrentSampleRate();
        bs = d->getCurrentBufferSizeSamples();
        workgroup = (bool) d->getWorkgroup();
        engine.audioDeviceAboutToStart (d);

        if (! realInputs)
        {
            // the racks read the channels they are set to, whatever the device has: declare them all as inputs
            int n = 2;
            for (int r = 0; r < engine.getNumRacks(); ++r)
                n = juce::jmax (n, engine.getRack (r).inputChannel.load() + 2);
            n = juce::jmin (n, 128);

            juce::BigInteger ins;
            ins.setRange (0, n, true);
            engine.setChannelMaps (ins, n, d->getActiveOutputChannels(), d->getOutputChannelNames().size());
            inPtrs.assign ((size_t) n, nullptr);
        }

        const auto cap = (size_t) ((secondsTotal + warmupSec + 6.0) * sr / juce::jmax (1, bs) * 1.3) + 4096;
        times.assign (cap, 0.0f);
        count = 0;
        pos = 0;
        stopped = false;
    }

    void audioDeviceStopped() override
    {
        stopped = true;
        engine.audioDeviceStopped();
    }

    void audioDeviceIOCallbackWithContext (const float* const* ins, int numIns, float* const* outs, int numOuts, int n,
                                           const juce::AudioIODeviceCallbackContext& ctx) override
    {
        const auto t0 = juce::Time::getHighResolutionTicks();

        if (realInputs)
        {
            engine.audioDeviceIOCallbackWithContext (ins, numIns, outs, numOuts, n, ctx);
        }
        else
        {
            if (pos + n > loopLen)
                pos = 0;

            for (size_t c = 0; c < inPtrs.size(); ++c)
            {
                const int b = (int) (c % (size_t) noise.getNumChannels());
                const int off = (int) ((juce::int64) pos + (juce::int64) (c / (size_t) noise.getNumChannels()) * 7919 + (juce::int64) c * 331) % loopLen;
                inPtrs[c] = noise.getReadPointer (b, off);
            }

            pos += n;
            engine.audioDeviceIOCallbackWithContext (inPtrs.data(), (int) inPtrs.size(), outs, numOuts, n, ctx);
        }

        for (int c = 0; c < numOuts; ++c)   // silence, whatever the racks or the master do
            if (outs[c] != nullptr)
                juce::FloatVectorOperations::clear (outs[c], n);

        const auto i = count.fetch_add (1, std::memory_order_relaxed);

        if ((size_t) i < times.size())
            times[(size_t) i] = (float) (juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) * 1000.0);
    }

    AudioEngine& engine;
    bool realInputs;
    int secondsTotal;
    double warmupSec;
    juce::AudioBuffer<float> noise;
    std::vector<const float*> inPtrs;
    std::vector<float> times;
    std::atomic<int> count { 0 };
    int pos = 0, loopLen = 0, bs = 0;
    double period = 0, sr = 0;
    bool workgroup = false;
    std::atomic<bool> stopped { false };
};

//==============================================================================
/** Runs the benchmark child (--bench-device) on a thread and keeps what it printed. */
struct PerfTestRunner::Child final : juce::Thread
{
    Child() : juce::Thread ("perf child") {}
    ~Child() override { kill(); stopThread (3000); }

    void kill() { proc.kill(); }

    void run() override
    {
        if (! proc.start (args, SpawnedProcess::wantStdOut | SpawnedProcess::wantStdErr))
        {
            output = "could not start the benchmark process";
            exitCode = -1;
            finished = true;
            return;
        }

        output = proc.readAllProcessOutput();
        exitCode = (int) proc.getExitCode();
        finished = true;
    }

    juce::StringArray args;
    SpawnedProcess proc;
    juce::String output;
    std::atomic<int> exitCode { 0 };
    std::atomic<bool> finished { false };
    juce::File jsonFile;
};

//==============================================================================
PerfTestRunner::PerfTestRunner (AudioEngine& e) : engine (e) {}

PerfTestRunner::~PerfTestRunner()
{
    stopTimer();

    if (running)
    {
        swap.reset();
        child.reset();
        testBusy = false;
    }
}

bool PerfTestRunner::isBusy() noexcept { return testBusy.load(); }

bool PerfTestRunner::start (const PerfOptions& o, juce::String& error)
{
    if (running)
        return false;

    if (! o.ignoreBusy)
        if (const auto other = findOtherAudioApp(); other.isNotEmpty())
        {
            error = "The audio device may be in use by " + other + ": the numbers would be wrong. Close it, or tick \"Measure even if another audio app is running\".";
            return false;
        }

    if (testBusy.exchange (true))
    {
        error = "Another test is already running.";
        return false;
    }

    opt = o;
    rackAcc.clear();
    measuring = false;
    progress = 0;
    startMs = juce::Time::getMillisecondCounterHiRes();

    auto* dev = engine.getDeviceManager().getCurrentAudioDevice();

    if (opt.source == PerfOptions::currentSession)
    {
        if (dev == nullptr) { error = "No audio device is open: choose one in SETTINGS > Audio device."; testBusy = false; return false; }
        if (engine.getNumRacks() == 0) { error = "The session has no racks to measure. Add racks, or use \"N racks of a plugin\"."; testBusy = false; return false; }

        deviceName = dev->getName();
        sampleRate = dev->getCurrentSampleRate();
        bufferSamples = dev->getCurrentBufferSizeSamples();
        numRacksStart = engine.getNumRacks();

        proxy = std::make_unique<Proxy> (engine, opt.realInputs, opt.seed, opt.noiseDb, opt.seconds, opt.warmupSec);
        swap = std::make_unique<EngineSwap> (engine, proxy.get());
        status = "Warming up...";

        if (! swap->engage())
        {
            error = "Could not take over the audio device.";
            swap.reset();
            proxy.reset();
            testBusy = false;
            return false;
        }
    }
    else
    {
        if (opt.pluginId.isEmpty()) { error = "Choose a plugin for the test racks."; testBusy = false; return false; }

        child = std::make_unique<Child>();
        child->jsonFile = juce::File::createTempFile (".json");
        child->args.add (juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName());
        child->args.addArray ({ "--bench-device", opt.format, opt.pluginId, juce::String (opt.racks), juce::String (opt.buffer) });
        child->args.add (opt.deviceHint.isNotEmpty() ? opt.deviceHint : (dev != nullptr ? dev->getName() : juce::String ("MacBook")));
        child->args.addArray ({ "--per-rack", juce::String (opt.perRack), "--multicore-only", "--seconds", juce::String (opt.seconds),
                                "--json", child->jsonFile.getFullPathName() });

        if (opt.workers >= 0)
            child->args.addArray ({ "--workers", juce::String (opt.workers) });

        deviceName = child->args[6];
        sampleRate = 48000.0;
        bufferSamples = opt.buffer;
        numRacksStart = opt.racks;
        status = "Loading " + juce::String (opt.racks * opt.perRack) + " plugin instances...";

        // the app lets go of the device's work (its own callback is off) while the child measures
        swap = std::make_unique<EngineSwap> (engine, nullptr);
        swap->engage (false);
        child->startThread();
    }

    running = true;
    startTimerHz (10);
    return true;
}

void PerfTestRunner::cancel()
{
    if (! running)
        return;

    stopTimer();

    if (opt.source == PerfOptions::currentSession)
        finishSession (true);
    else
        finishSynthetic (true);
}

void PerfTestRunner::done (Result r, bool cancelled)
{
    running = false;
    progress = 1.0;
    testBusy = false;
    auto cb = onFinished;
    if (cb)
        cb (r, cancelled);
}

void PerfTestRunner::timerCallback()
{
    const auto now = juce::Time::getMillisecondCounterHiRes();
    const auto elapsed = (now - startMs) * 0.001;

    if (opt.source == PerfOptions::currentSession)
    {
        if (proxy->stopped.load())      // the device went away or restarted (the user changed it)
        {
            stopTimer();
            finishSession (true);
            return;
        }

        if (! measuring && elapsed >= opt.warmupSec)
        {
            measuring = true;
            measureStartMs = now;
            th0 = sampleThreads();
            late0 = engine.dropouts.getLate();
            skipped0 = engine.dropouts.getSkipped();
            silent0 = engine.dropouts.getSilent();
            status = "Measuring...";
        }

        if (measuring)   // which racks work most (their own timing, read ~10x/s)
            for (int i = 0; i < engine.getNumRacks(); ++i)
            {
                auto& rk = engine.getRack (i);
                auto& a = rackAcc[rk.getId()];
                a.name = rk.name;
                a.sum += rk.cpuMs.load();
                ++a.n;
            }

        progress = juce::jlimit (0.0, 1.0, elapsed / (opt.warmupSec + opt.seconds));
        status = measuring ? "Measuring... " + juce::String ((int) juce::jmax (0.0, opt.warmupSec + opt.seconds - elapsed)) + " s left" : "Warming up...";

        if (onProgress) onProgress();

        if (elapsed >= opt.warmupSec + opt.seconds)
        {
            stopTimer();
            finishSession (false);
        }
    }
    else
    {
        // the child loads the plugins (unknown time), warms up 2 s and measures: estimate the bar
        const auto expected = 6.0 + opt.racks * opt.perRack * 0.15 + 2.0 + opt.seconds;
        progress = juce::jlimit (0.0, 0.97, elapsed / expected);
        status = elapsed < 4.0 + opt.racks * opt.perRack * 0.15 ? "Loading plugins..." : "Measuring...";

        if (onProgress) onProgress();

        if (child->finished.load())
        {
            stopTimer();
            finishSynthetic (false);
        }
    }
}

void PerfTestRunner::finishSession (bool cancelled)
{
    const auto endMs = juce::Time::getMillisecondCounterHiRes();
    const auto th1 = sampleThreads();
    const auto late1 = engine.dropouts.getLate(), skipped1 = engine.dropouts.getSkipped(), silent1 = engine.dropouts.getSilent();
    const auto lost = proxy->stopped.load() && ! cancelled;
    const bool parallel = engine.isParallel();
    const int workers = engine.getWorkerThreadsSetting() < 0 ? WorkerPool::getRecommendedWorkerCount() : engine.getWorkerThreadsSetting();

    swap.reset();                       // engine back on the device: no more writes to the proxy's data
    Result r;
    r.whenMs = juce::Time::currentTimeMillis();

    if (! cancelled)
    {
        r.kind = "session";
        r.source = "Current session";
        r.device = deviceName;
        r.sampleRate = proxy->sr > 0 ? proxy->sr : sampleRate;
        r.bufferSamples = proxy->bs > 0 ? proxy->bs : bufferSamples;
        r.budgetMs = proxy->period;
        r.racks = numRacksStart;
        r.workers = parallel ? workers : 0;
        r.workgroup = proxy->workgroup;
        r.realInputs = opt.realInputs;
        r.seconds = (endMs - measureStartMs) * 0.001;
        r.engineLate = (int) (late1 - late0);
        r.skipped = (int) (skipped1 - skipped0);
        r.silent = (int) (silent1 - silent0);

        const auto n = juce::jmin ((int) proxy->count.load(), (int) proxy->times.size());
        const auto skip = (size_t) juce::jmax (0.0, opt.warmupSec * r.sampleRate / juce::jmax (1, r.bufferSamples));
        std::vector<float> t (proxy->times.begin(), proxy->times.begin() + n);
        computeStats (r, t, skip);

        if (measuring)
            r.threads = threadLoads (th0, th1, r.seconds);

        std::vector<RackLoad> racks;
        for (auto& [id, a] : rackAcc)
            if (a.n > 0 && a.sum / a.n > 0.001)
                racks.push_back ({ a.name, a.sum / a.n });
        std::sort (racks.begin(), racks.end(), [] (const RackLoad& x, const RackLoad& y) { return x.avgMs > y.avgMs; });
        if (racks.size() > 5) racks.resize (5);
        r.topRacks = racks;

        if (lost)
            r.error = "The audio device changed or stopped during the test.";
        else if (! measuring)
            r.error = "The test ended before the measuring started.";

        if (extraDiagnostics) extraDiagnostics (r);
        judge (r, opt.thresholds);
    }

    proxy.reset();
    done (std::move (r), cancelled);
}

void PerfTestRunner::finishSynthetic (bool cancelled)
{
    Result r;
    r.whenMs = juce::Time::currentTimeMillis();
    juce::String output;
    juce::File jsonFile;

    if (child != nullptr)
    {
        if (cancelled)
            child->kill();

        child->stopThread (4000);
        output = child->output;
        jsonFile = child->jsonFile;
        child.reset();
    }

    swap.reset();   // the app's engine back on the device

    if (! cancelled)
    {
        const auto v = juce::JSON::parse (jsonFile);

        if (v.isObject())
        {
            r = fromVar (v);
            r.whenMs = juce::Time::currentTimeMillis();
        }
        else
        {
            r.error = "The test process gave no result: " + output.trim().fromLastOccurrenceOf ("\n", false, false).substring (0, 160);
        }

        r.kind = "synthetic";
        r.source = juce::String (opt.racks) + " racks x " + juce::String (opt.perRack) + " " + opt.pluginName;
        r.plugin = opt.pluginName;
        r.racks = opt.racks;
        r.perRack = opt.perRack;
        r.realInputs = false;
        judge (r, opt.thresholds);
    }

    jsonFile.deleteFile();
    done (std::move (r), cancelled);
}

//==============================================================================
// Latency test
//==============================================================================
struct LatencyRunner::Proxy final : juce::AudioIODeviceCallback
{
    Proxy (AudioEngine& e) : engine (e) {}

    /** mode 0: the device only (the engine is off). mode 1: the signal goes into one rack's input inside the engine. */
    void arm (int m, std::vector<float> sig, int totalLen, int outC, int inC, int rackInCh, bool rackStereoIn, int rackOutCh)
    {
        mode = m;
        play = std::move (sig);
        rec.assign ((size_t) totalLen, 0.0f);
        outCompact = outC;
        inCompact = inC;
        rackIn = rackInCh;
        rackStereo = rackStereoIn;
        rackOut = rackOutCh;
        pos = 0;
        done = false;
    }

    void audioDeviceAboutToStart (juce::AudioIODevice* d) override
    {
        sr = d->getCurrentSampleRate();
        bs = d->getCurrentBufferSizeSamples();
        inLat = d->getInputLatencyInSamples();
        outLat = d->getOutputLatencyInSamples();
        started = true;

        if (mode == 1)
        {
            engine.audioDeviceAboutToStart (d);
            nIn = juce::jlimit (2, 128, rackIn + 2);
            nOut = juce::jlimit (2, 128, rackOut + 2);
            juce::BigInteger ins, outs;
            ins.setRange (0, nIn, true);
            outs.setRange (0, nOut, true);
            engine.setChannelMaps (ins, nIn, outs, nOut);
            inBuf.setSize (nIn, 8192);
            outBuf.setSize (nOut, 8192);
            inBuf.clear();
            inPtrs.assign ((size_t) nIn, nullptr);
            outPtrs.assign ((size_t) nOut, nullptr);
        }
    }

    void audioDeviceStopped() override
    {
        if (mode == 1 && started)
            engine.audioDeviceStopped();
        started = false;
    }

    void audioDeviceIOCallbackWithContext (const float* const* ins, int numIns, float* const* outs, int numOuts, int n,
                                           const juce::AudioIODeviceCallbackContext& ctx) override
    {
        const int p = pos.load (std::memory_order_relaxed);
        const int total = (int) rec.size();
        const int m = juce::jmax (0, juce::jmin (n, total - p));

        if (mode == 0)
        {
            for (int c = 0; c < numOuts; ++c)
                if (outs[c] != nullptr)
                    juce::FloatVectorOperations::clear (outs[c], n);

            if (outCompact >= 0 && outCompact < numOuts && outs[outCompact] != nullptr)
                for (int i = 0; i < m && p + i < (int) play.size(); ++i)
                    outs[outCompact][i] = play[(size_t) (p + i)];

            if (inCompact >= 0 && inCompact < numIns && ins[inCompact] != nullptr)
                for (int i = 0; i < m; ++i)
                    rec[(size_t) (p + i)] = ins[inCompact][i];
        }
        else if (n <= 8192)
        {
            // the stimulus only on the rack's input (everything else silent), the rack's output recorded before the device is cleared
            for (int c = 0; c < nIn; ++c)
            {
                const bool on = c == rackIn || (rackStereo && c == rackIn + 1);

                if (on && m > 0)
                    for (int i = 0; i < n; ++i)
                        inBuf.setSample (c, i, p + i < (int) play.size() ? play[(size_t) (p + i)] : 0.0f);
                else
                    inBuf.clear (c, 0, n);

                inPtrs[(size_t) c] = inBuf.getReadPointer (c);
            }

            for (int c = 0; c < nOut; ++c)
                outPtrs[(size_t) c] = outBuf.getWritePointer (c);

            outBuf.clear();
            engine.audioDeviceIOCallbackWithContext (inPtrs.data(), nIn, outPtrs.data(), nOut, n, ctx);

            for (int i = 0; i < m; ++i)
                rec[(size_t) (p + i)] = outBuf.getSample (rackOut, i);

            for (int c = 0; c < numOuts; ++c)
                if (outs[c] != nullptr)
                    juce::FloatVectorOperations::clear (outs[c], n);
        }

        pos.store (p + n, std::memory_order_release);

        if (p + n >= total)
            done = true;
    }

    AudioEngine& engine;
    int mode = 0;
    std::vector<float> play, rec;
    int outCompact = -1, inCompact = -1, rackIn = 0, rackOut = 0, nIn = 0, nOut = 0, bs = 0, inLat = 0, outLat = 0;
    bool rackStereo = true, started = false;
    double sr = 0;
    std::atomic<int> pos { 0 };
    std::atomic<bool> done { false };
    juce::AudioBuffer<float> inBuf, outBuf;
    std::vector<const float*> inPtrs;
    std::vector<float*> outPtrs;
};

struct LatencyRunner::Analysis
{
    std::atomic<bool> finished { false };
    std::vector<int> lags;
    double confidence = 0;
};

static int compactIndex (const juce::BigInteger& active, int channel)
{
    if (! active[channel])
        return -1;

    int n = 0;
    for (int i = 0; i < channel; ++i)
        n += active[i] ? 1 : 0;
    return n;
}

LatencyRunner::LatencyRunner (AudioEngine& e) : engine (e) {}

LatencyRunner::~LatencyRunner()
{
    stopTimer();

    if (running)
    {
        swap.reset();
        testBusy = false;
    }
}

bool LatencyRunner::start (const LatencyOptions& o, juce::String& error)
{
    if (running)
        return false;

    auto* dev = engine.getDeviceManager().getCurrentAudioDevice();

    if (dev == nullptr) { error = "No audio device is open: choose one in SETTINGS > Audio device."; return false; }
    if (! o.doLoop && ! o.doRack) { error = "Nothing to measure: turn on the loopback, the rack, or both."; return false; }

    if (o.doRack)
    {
        auto* rk = engine.findRack (o.rackId);
        if (rk == nullptr) { error = "Choose a rack."; return false; }
        if (rk->inputChannel.load() < 0 || rk->outputChannel.load() < 0) { error = "That rack has no device input or output set."; return false; }
    }

    if (! o.ignoreBusy)
        if (const auto other = findOtherAudioApp(); other.isNotEmpty())
        {
            error = "The audio device may be in use by " + other + ": the numbers would be wrong. Close it, or tick \"Measure even if another audio app is running\".";
            return false;
        }

    if (testBusy.exchange (true))
    {
        error = "Another test is already running.";
        return false;
    }

    opt = o;
    result = {};
    result.whenMs = juce::Time::currentTimeMillis();
    result.device = dev->getName();
    result.sampleRate = dev->getCurrentSampleRate();
    result.bufferSamples = dev->getCurrentBufferSizeSamples();
    result.deviceInLatency = dev->getInputLatencyInSamples();
    result.deviceOutLatency = dev->getOutputLatencyInSamples();
    result.signal = signalName (opt.signal);
    result.reps = opt.reps;
    progress = 0;
    running = true;
    proxy = std::make_unique<Proxy> (engine);
    swap = std::make_unique<EngineSwap> (engine, proxy.get());
    beginStep (opt.doLoop ? 0 : 1);
    startTimerHz (10);
    return true;
}

void LatencyRunner::beginStep (int s)
{
    step = s;
    stepStartMs = juce::Time::getMillisecondCounterHiRes();
    const auto sr = result.sampleRate;
    const int len = opt.signal == Signal::click ? 1 : (opt.signal == Signal::sweep ? 4096 : 2048);
    const int maxLag = juce::jmax (256, (int) (opt.maxLatencyMs * 0.001 * sr));
    const int period = maxLag + len + 4096;
    const int total = (opt.reps + 2) * period;
    auto stim = makeStimulus (opt.signal, len, opt.seed, sr);
    const auto g = (float) juce::Decibels::decibelsToGain (opt.levelDb);

    std::vector<float> play ((size_t) total, 0.0f);
    for (int k = 0; k < opt.reps; ++k)
        for (int i = 0; i < len; ++i)
            play[(size_t) ((k + 1) * period + i)] = stim[(size_t) i] * g;

    if (s == 0)
    {
        const auto ch = engine.getDeviceChannels();
        const auto o = compactIndex (ch.activeOuts, opt.loopOut), in = compactIndex (ch.activeIns, opt.loopIn);
        result.loopOut = opt.loopOut < ch.outs.size() ? ch.outs[opt.loopOut] : "out " + juce::String (opt.loopOut + 1);
        result.loopIn = opt.loopIn < ch.ins.size() ? ch.ins[opt.loopIn] : "in " + juce::String (opt.loopIn + 1);

        if (o < 0 || in < 0)
        {
            result.error = "The chosen loopback channels are not active on the device (SETTINGS > Audio device).";
            finish (false);
            return;
        }

        proxy->arm (0, std::move (play), total, o, in, 0, false, 0);
        status = "Playing the test signal on " + result.loopOut + "...";
        swap->engage();   // engine off, proxy on: the device only
    }
    else
    {
        auto* rk = engine.findRack (opt.rackId);
        if (rk == nullptr) { result.error = "The rack is gone."; finish (false); return; }

        result.rackName = rk->name;
        result.rackPluginLatency = rk->getLatencySamples();
        result.rackReportedTotal = rk->totalLatencySamples.load();
        proxy->arm (1, std::move (play), total, -1, -1, rk->inputChannel.load(), rk->stereoInput.load(), rk->outputChannel.load());
        status = "Sending the signal through \"" + rk->name + "\"...";
        swap->engage();   // the proxy runs the engine with the signal on the rack's input
    }

}

void LatencyRunner::timerCallback()
{
    const auto now = juce::Time::getMillisecondCounterHiRes();

    if (step == 2)   // analysing on a worker
    {
        if (analysis != nullptr && analysis->finished.load())
        {
            stopTimer();
            finish (false);
        }
        return;
    }

    const auto total = (double) proxy->rec.size() / juce::jmax (1.0, result.sampleRate);
    const auto elapsed = (now - stepStartMs) * 0.001;
    const double stepsTotal = (opt.doLoop ? 1 : 0) + (opt.doRack ? 1 : 0);
    const double stepIndex = (opt.doLoop && step == 1) ? 1 : 0;
    progress = juce::jlimit (0.0, 0.98, (stepIndex + juce::jmin (1.0, elapsed / total)) / stepsTotal);

    if (onProgress) onProgress();

    if (proxy->done.load())
        endStep (false);
    else if (elapsed > total + 3.0)
        endStep (true);
}

void LatencyRunner::endStep (bool timedOut)
{
    stopTimer();
    const auto inLat = proxy->inLat, outLat = proxy->outLat;
    swap->release();
    juce::ignoreUnused (inLat, outLat);

    if (timedOut)
    {
        result.error = "The audio device did not deliver the test blocks in time.";
        finish (false);
        return;
    }

    // look for the stimulus after each trigger, on a worker (a sweep search is a lot of multiplications)
    const int len = opt.signal == Signal::click ? 1 : (opt.signal == Signal::sweep ? 4096 : 2048);
    const int maxLag = juce::jmax (256, (int) (opt.maxLatencyMs * 0.001 * result.sampleRate));
    const int period = maxLag + len + 4096;
    const auto stim = makeStimulus (opt.signal, len, opt.seed, result.sampleRate);
    auto a = std::make_shared<Analysis>();
    analysis = a;
    auto rec = std::make_shared<std::vector<float>> (std::move (proxy->rec));
    const int reps = opt.reps, thisStep = step;
    step = 2;
    status = "Analysing...";
    startTimerHz (10);

    juce::Thread::launch ([a, rec, stim, reps, period, maxLag, len]
    {
        std::vector<double> conf;

        for (int k = 0; k < reps; ++k)
        {
            const int start = (k + 1) * period;
            double c = 0;
            const auto lag = findLag (stim, rec->data() + start, juce::jmin ((int) rec->size() - start, period), juce::jmin (maxLag, period - len), c);
            a->lags.push_back (lag);
            conf.push_back (c);
        }

        std::sort (conf.begin(), conf.end());
        a->confidence = conf.empty() ? 0.0 : conf[conf.size() / 2];
        a->finished = true;
    });

    pendingStep = thisStep;
}

void LatencyRunner::finish (bool cancelled)
{
    stopTimer();
    swap.reset();

    if (! cancelled && result.error.isEmpty() && analysis != nullptr)
    {
        std::vector<int> lags;
        for (auto l : analysis->lags) if (l >= 0) lags.push_back (l);
        std::sort (lags.begin(), lags.end());

        if (lags.empty() || analysis->confidence < 8.0)
        {
            result.error = pendingStep == 0
                ? "No test signal came back (confidence " + juce::String (analysis->confidence, 1) + "). Connect output \"" + result.loopOut
                      + "\" to input \"" + result.loopIn + "\" with a cable (or a loopback in the interface), and raise the level if it is low."
                : "The rack did not pass the test signal (confidence " + juce::String (analysis->confidence, 1)
                      + "). Is it muted or bypassed with a plugin that removes the signal?";
        }
        else
        {
            const int med = lags[lags.size() / 2];

            if (pendingStep == 0)
            {
                result.loopMeasured = true;
                result.loopMedian = med; result.loopMin = lags.front(); result.loopMax = lags.back();
                result.loopConfidence = analysis->confidence;
            }
            else
            {
                result.rackMeasured = true;
                result.rackMedian = med; result.rackMin = lags.front(); result.rackMax = lags.back();
            }
        }
    }

    analysis.reset();

    // the second step, if both were asked and the first one worked
    if (! cancelled && result.error.isEmpty() && opt.doLoop && opt.doRack && pendingStep == 0)
    {
        proxy = std::make_unique<Proxy> (engine);
        swap = std::make_unique<EngineSwap> (engine, proxy.get());
        beginStep (1);
        startTimerHz (10);
        return;
    }

    running = false;
    progress = 1.0;
    testBusy = false;
    proxy.reset();
    auto r = result;
    if (onFinished)
        onFinished (r, cancelled);
}

void LatencyRunner::cancel()
{
    if (! running)
        return;

    stopTimer();
    analysis.reset();
    swap.reset();
    finish (true);
}

//==============================================================================
// Self test
//==============================================================================
void runPerfSelfTest (const std::function<void (bool, const juce::String&)>& check)
{
    // statistics: 1000 callbacks of 0.1 ms, one of 0.5 ms (budget 0.333 ms)
    {
        Result r;
        r.budgetMs = 0.333; r.sampleRate = 48000; r.bufferSamples = 16;
        std::vector<float> t (1100, 0.1f);
        t[500] = 0.5f;
        for (int i = 0; i < 100; ++i) t[(size_t) i] = 9.0f;   // warm-up, ignored
        computeStats (r, t, 100);
        check (r.callbacks == 1000 && r.late == 1 && std::abs (r.worstMs - 0.5) < 1e-6 && std::abs (r.p50Ms - 0.1) < 1e-6, "perf: statistics skip the warm-up and count the late one");
        judge (r, {});
        check (r.verdict == Verdict::insufficient && r.advice.contains ("1 of 1000"), "perf: one late callback = not enough (tolerance 0)");
        Thresholds tol; tol.lateTolerated = 1;
        judge (r, tol);
        check (r.verdict == Verdict::limit, "perf: tolerated late callback still reports the thin margin");

        for (auto& x : t) x = 0.1f;
        computeStats (r, t, 0);
        judge (r, {});
        check (r.verdict == Verdict::ok && std::abs (r.worstPct() - 0.1 / 0.333 * 100.0) < 0.5, "perf: light load is OK");
        check (suggestBuffer (0.5, 48000.0, 70.0) == 64, "perf: suggested buffer for a 0.5 ms worst case at 70% is 64");

        const auto back = fromVar (toVar (r));
        check (back.callbacks == r.callbacks && back.verdict == r.verdict && std::abs (back.worstMs - r.worstMs) < 1e-9 && back.hist == r.hist, "perf: result survives JSON");
    }

    // history file
    {
        auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("sr-perf-selftest");
        dir.deleteRecursively();
        dir.createDirectory();
        Result r; r.whenMs = 1000; r.budgetMs = 1; r.callbacks = 100; r.verdict = Verdict::ok;
        juce::Array<juce::var> h;
        for (int i = 0; i < 5; ++i) h.add (toVar (r));
        saveHistory (dir, h, 3);
        check (loadHistory (dir).size() == 3, "perf: history keeps the newest entries");
        const auto f = writeReport (dir, "report", toText (r), toVar (r), 2);
        check (f.existsAsFile() && dir.getNumberOfChildFiles (juce::File::findFiles, "report*.json") == 1, "perf: report written as text and JSON");
        dir.deleteRecursively();
    }

    // latency: find a known delay in each signal, with noise, and refuse silence
    {
        const double sr = 48000.0;
        for (auto sig : { Signal::noise, Signal::sweep, Signal::click })
        {
            const int len = sig == Signal::click ? 1 : 2048;
            const auto stim = makeStimulus (sig, len, 5, sr);
            std::vector<float> rec (8192, 0.0f);
            juce::Random rnd (3);
            for (auto& v : rec) v = (rnd.nextFloat() - 0.5f) * 0.002f;
            const int delay = 1234;
            for (int i = 0; i < len; ++i) rec[(size_t) (delay + i)] += stim[(size_t) i] * 0.1f;
            double conf = 0;
            const auto lag = findLag (stim, rec.data(), (int) rec.size(), 4000, conf);
            check (lag == delay && conf > 8.0, juce::String ("latency: ") + signalName (sig) + " found at the right sample");
        }

        const auto stim = makeStimulus (Signal::noise, 2048, 5, sr);
        std::vector<float> quiet (8192, 0.0f);
        juce::Random rnd (4);
        for (auto& v : quiet) v = (rnd.nextFloat() - 0.5f) * 0.01f;
        double conf = 0;
        findLag (stim, quiet.data(), (int) quiet.size(), 4000, conf);
        check (conf < 8.0, "latency: noise only is not mistaken for a signal");
    }
}

} // namespace stagerack::perf
