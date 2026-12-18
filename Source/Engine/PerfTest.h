#pragma once

#include "AudioEngine.h"
#include "PerfStats.h"

namespace stagerack::perf
{

//==============================================================================
/** Name of another audio app or another StageRack process that is running (it would falsify a measurement), or empty. */
juce::String findOtherAudioApp();

/** Takes the app's engine off the device for a while and puts a test callback in its place; puts
    it back afterwards (the same remove / add that "DSP threads" does: the racks are re-prepared and
    their hops re-spread by AudioEngine::prepare). Message thread. */
class EngineSwap
{
public:
    EngineSwap (AudioEngine& e, juce::AudioIODeviceCallback* p) : engine (e), proxy (p) {}
    ~EngineSwap() { release(); }

    /** False when no device is open. `keepProxy` false: the engine is only taken off (a child process runs the test). */
    bool engage (bool withProxy = true);
    void release();
    bool isEngaged() const noexcept { return engaged; }

private:
    AudioEngine& engine;
    juce::AudioIODeviceCallback* proxy;
    bool engaged = false, proxyAdded = false;
};

//==============================================================================
struct PerfOptions
{
    enum Source { currentSession, synthetic };

    Source source = currentSession;
    int seconds = 30;
    double warmupSec = 2.0;
    bool realInputs = false;          // false: seeded noise on every input a rack reads
    int seed = 1;
    double noiseDb = -20.0;
    Thresholds thresholds;
    bool ignoreBusy = false;          // measure even if another audio app is running

    // synthetic: N racks x a plugin, in a child process (the same code as --bench-device)
    juce::String format, pluginId, pluginName, deviceHint;
    int racks = 8, perRack = 1, buffer = 32, workers = -1;
};

/** The performance test (message thread; a Timer drives it). */
class PerfTestRunner final : private juce::Timer
{
public:
    explicit PerfTestRunner (AudioEngine&);
    ~PerfTestRunner() override;

    bool start (const PerfOptions&, juce::String& error);
    void cancel();
    bool isRunning() const noexcept   { return running; }
    double getProgress() const noexcept { return progress; }
    juce::String getStatus() const    { return status; }

    /** cancelled = true: the result is empty. */
    std::function<void (const Result&, bool cancelled)> onFinished;
    std::function<void()> onProgress;

    /** Hook for the engine diagnostics that the engine-sched work adds (EngineDiagnostics): called at the end
        of a session run, may add lines to the result (threads, hop waits...). Unused today. */
    std::function<void (Result&)> extraDiagnostics;

    static bool isBusy() noexcept;

private:
    struct Proxy;
    struct Child;

    void timerCallback() override;
    void finishSession (bool cancelled);
    void finishSynthetic (bool cancelled);
    void done (Result r, bool cancelled);

    AudioEngine& engine;
    PerfOptions opt;
    std::unique_ptr<Proxy> proxy;
    std::unique_ptr<EngineSwap> swap;
    std::unique_ptr<Child> child;
    bool running = false;
    double progress = 0;
    juce::String status;
    double startMs = 0, measureStartMs = 0;
    bool measuring = false;
    std::vector<ThreadSample> th0;
    juce::uint32 late0 = 0, skipped0 = 0, silent0 = 0;
    struct RackAcc { juce::String name; double sum = 0; int n = 0; };
    std::map<int, RackAcc> rackAcc;
    juce::String deviceName;
    double sampleRate = 0;
    int bufferSamples = 0, numRacksStart = 0;
};

//==============================================================================
struct LatencyOptions
{
    Signal signal = Signal::noise;
    int reps = 8;
    double levelDb = -20.0;
    int seed = 1;
    int maxLatencyMs = 200;           // how far the search looks
    bool doLoop = true;               // out -> cable -> in on the device
    int loopOut = 0, loopIn = 0;      // device channel numbers (0-based, as in the device's channel list)
    bool doRack = false;              // inside the engine: one rack's input -> output (digital, no cable)
    int rackId = -1;
    bool ignoreBusy = false;
};

/** The latency test (message thread). */
class LatencyRunner final : private juce::Timer
{
public:
    explicit LatencyRunner (AudioEngine&);
    ~LatencyRunner() override;

    bool start (const LatencyOptions&, juce::String& error);
    void cancel();
    bool isRunning() const noexcept   { return running; }
    double getProgress() const noexcept { return progress; }
    juce::String getStatus() const    { return status; }

    std::function<void (const LatencyResult&, bool cancelled)> onFinished;
    std::function<void()> onProgress;

private:
    struct Proxy;
    struct Analysis;

    void timerCallback() override;
    void beginStep (int step);
    void endStep (bool timedOut);
    void finish (bool cancelled);

    AudioEngine& engine;
    LatencyOptions opt;
    std::unique_ptr<Proxy> proxy;
    std::unique_ptr<EngineSwap> swap;
    std::shared_ptr<Analysis> analysis;
    LatencyResult result;
    bool running = false;
    double progress = 0;
    juce::String status;
    int pendingStep = 0;
    int step = 0;            // 0 = loopback, 1 = rack, 2 = analysing
    double stepStartMs = 0;
};

/** Self test of the statistics, verdicts, JSON and lag detection (no device). */
void runPerfSelfTest (const std::function<void (bool, const juce::String&)>& check);

} // namespace stagerack::perf
