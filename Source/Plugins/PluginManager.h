#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <deque>
#include <map>

namespace stagerack
{

/**
    Plugin formats, the list of known plugins and plugin creation.

    Scanning runs each plugin in a separate child process ("StageRack --scan-plugin ..."),
    several in parallel; a plugin that crashes or hangs while scanning is blacklisted
    instead of taking the host down.
*/
class PluginManager final : private juce::ChangeListener
{
public:
    PluginManager();
    ~PluginManager() override;

    static void addAllFormats (juce::AudioPluginFormatManager&);

    /** Settings a plugin needs when the user inserts it fresh (not when it comes back from a
        session, a copy or a scene, which keep their own state). Returns what it changed.
        EverClean (Everworks) loads with "Active" off, i.e. doing nothing: switched on here,
        so it works right away and its hop is seen (and spread) at insertion. */
    static juce::String applyInsertDefaults (juce::AudioPluginInstance&);

    juce::AudioPluginFormatManager& getFormatManager() noexcept    { return formatManager; }
    juce::KnownPluginList& getKnownList() noexcept                  { return knownList; }
    juce::PropertiesFile& getSettings() noexcept                    { return *settings; }
    juce::File getDeadMansPedalFile() const;

    using Callback = std::function<void (std::unique_ptr<juce::AudioPluginInstance>, const juce::String& error)>;

    /** Creates a plugin asynchronously; the callback always runs on the message thread.
        Creations run one at a time; a type marked "crashes on load" is not created (the callback
        gets nullptr and crashOnLoadError), unless plugins are isolated. */
    void createPlugin (const juce::PluginDescription&, double sampleRate, int blockSize, Callback);

    //==============================================================================
    // Crash on load. Some plugins take the whole app down while they are created (e.g. a Waves
    // AU whose license engine was updated under an older WaveShell: SIGSEGV in its static init),
    // and reopening the session crashed again every time. While a plugin is being created in the
    // app, a small file names it; if the app dies then, the next start finds it and the type is
    // left out (its slots keep the saved plugin, shown NOT LOADED) until the user tries again.
    // The hop probe child gives the same evidence before the app ever creates the type.
    static constexpr const char* crashOnLoadError = "This plugin crashed StageRack while loading: left out";

    bool isCrashOnLoad (const juce::PluginDescription&) const;
    void setCrashOnLoad (const juce::PluginDescription&, bool);
    /** Startup: plugins that were being created when the previous run died (file removed). */
    juce::Array<juce::PluginDescription> takeCrashedWhileLoading();
    /** Clean quit: no plugin is "being loaded" any more. */
    void clearLoadingMarker();
    /** Tests: the marker file. */
    static juce::File getLoadingMarkerFile();

    /** EXPERIMENTAL (setting "isolatePlugins"): plugins created from now on run in a child process
        (sandbox::SandboxedPlugin). */
    static inline std::atomic<bool> isolatePlugins { false };

    /** Finds a known plugin from a saved description (matching by uid/identifier). */
    std::optional<juce::PluginDescription> findKnown (const juce::PluginDescription&) const;

    /** Entry point of the scanner child process. Returns the process exit code. */
    static int runScannerChild (const juce::StringArray& args);
    static constexpr const char* scanArgument = "--scan-plugin";

    static juce::File getDataDirectory();

    /** Stops the background probe and writes plugin list, latencies and settings now. */
    void saveAll();

    //==============================================================================
    // Plugin latency, shown in the browser. Learned whenever a plugin is loaded, or measured
    // on request in child processes (same isolation as the scan).
    static constexpr float latencyUnknown = -1.0f, latencyFailed = -2.0f;

    /** Latency in ms, or latencyUnknown / latencyFailed. Any thread. */
    float getLatencyMs (const juce::PluginDescription&) const;
    void recordLatency (const juce::PluginDescription&, int samples, double sampleRate);

    /** Measures every plugin whose latency is unknown, in the background. */
    void startLatencyProbe();
    void stopLatencyProbe();
    bool isProbingLatency() const;
    int getNumUnknownLatencies() const;
    std::pair<int, int> getLatencyProbeProgress() const;   // done, total

    static int runLatencyProbeChild (const juce::StringArray& args);
    static constexpr const char* latencyArgument = "--probe-latency";

    //==============================================================================
    // Periodic hop (HopAligner) of each plugin type, measured in the same child process as the
    // latency, before the first instance of the type is created in the app. Measuring the hop
    // means running the plugin right after it is created, on the message thread: Shadow Hills
    // (Plugin Alliance AU) crashed there while its own init thread was still running. Types
    // with no hop are then never run that way, and a type that crashes the child never is.
    static constexpr int hopUnknown = -1, hopFailed = -2;   // otherwise the hop in samples, 0 = none

    /** Hop in samples, 0 (none), hopUnknown or hopFailed. Any thread. */
    int getHopSamples (const juce::PluginDescription&) const;
    /** Whether a freshly created instance may be run to measure its hop (any thread). */
    bool mayMeasureNewInstance (const juce::PluginDescription& d) const   { const auto h = getHopSamples (d); return h > 0 || h == hopUnknown; }
    /** Whether a running instance may be measured (only a type that crashed the probe may not). */
    bool mayMeasureRunningInstance (const juce::PluginDescription& d) const { return getHopSamples (d) != hopFailed; }

private:
    class LatencyProbe;
    class HopProbe;
    struct ProbeResult { float ms = -2.0f; int hop = -2; bool crashedCreating = false; };
    static std::unique_ptr<juce::ChildProcess> startProbeChild (const juce::PluginDescription&, const juce::File& in, const juce::File& out);
    static ProbeResult readProbeResult (const juce::File& out);
    void setHop (const juce::PluginDescription&, int samples);
    void requestHopProbe (const juce::PluginDescription&, std::function<void()> then);
    void createPluginNow (const juce::PluginDescription&, double sampleRate, int blockSize, Callback);
    void startNextCreation();

    struct Creation { juce::PluginDescription desc; double sampleRate; int blockSize; Callback cb; };
    std::deque<Creation> creations;   // message thread; front = the one being created
    bool creating = false;
    void saveLatencies();
    void setLatency (const juce::PluginDescription&, float ms);

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void saveList();

    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownList;
    std::unique_ptr<juce::PropertiesFile> settings;

    mutable juce::CriticalSection latencyLock;
    std::map<juce::String, float> latencies;   // createIdentifierString() -> ms
    bool latenciesDirty = false;
    std::unique_ptr<LatencyProbe> latencyProbe;
    std::map<juce::String, int> hops;          // hopKey() -> samples / hopFailed
    std::unique_ptr<HopProbe> hopProbe;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
};

} // namespace stagerack
