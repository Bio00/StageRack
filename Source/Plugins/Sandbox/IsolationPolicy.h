#pragma once

#include <JuceHeader.h>
#include <atomic>

namespace stagerack::sandbox
{

/*  PLUGIN ISOLATION settings (SETTINGS > Performance > Plugin isolation). The decisions live here
    so that PluginManager, Session and the proxy (SandboxedPlugin) share one source of truth.
    Everything is app setting (not per session). Default: OFF. Feature switch: features::isolation. */
struct IsolationPolicy
{
    enum class Mode        { off = 0, chosen = 1, all = 2 };     // chosen = listed + unstable plugins only
    enum class CrashAction { dry = 0, silence = 1 };              // what the slot does while its process is gone

    struct Config
    {
        Mode mode = Mode::off;
        CrashAction action = CrashAction::dry;
        bool autoUnstable = true;     // "chosen": also plugins that crashed StageRack / their own process before
        bool autoRestart = true;
        int maxRestarts = 5;          // within windowMinutes; then the slot stays down until "Restart now"
        int windowMinutes = 10;
        bool notify = true;           // log + slot badge + event list
        juce::StringArray always, never;   // plugin names
    };

    /** Reads the settings (message thread, at start). */
    static void load (juce::PropertiesFile&);
    static void save (juce::PropertiesFile&);

    static Config get();
    static void set (const Config&);          // saves too

    /** The decision for a plugin about to be created. crashedOnLoad = PluginManager::isCrashOnLoad. */
    static bool shouldIsolate (const juce::PluginDescription&, bool crashedOnLoad);
    /** Any plugin may be isolated (menu / settings visible, badge...). */
    static bool isActive() noexcept;

    /** A child process died (name = plugin). Counts it (unstable list) and logs it. */
    static void noteCrash (const juce::String& plugin);
    static int crashCount (const juce::String& plugin);
    static juce::StringArray crashedPlugins();
    static void forgetCrashes (const juce::String& plugin);

    /** Events for the log, the SETTINGS panel and the slot badge. Any thread. */
    static void logEvent (const juce::String& text);
    static juce::StringArray recentEvents();
    static juce::File logFile();
    static std::atomic<int>& eventCounter() noexcept;

    /** Message thread: restart the children that gave up (SETTINGS "Restart now"). */
    static void restartAllFailed();
};

} // namespace stagerack::sandbox
