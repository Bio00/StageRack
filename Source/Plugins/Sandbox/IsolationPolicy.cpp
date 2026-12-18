#include "IsolationPolicy.h"
#include "../PluginManager.h"
#include "../../Engine/Features.h"

namespace stagerack::sandbox
{

namespace
{
    juce::CriticalSection lock;
    IsolationPolicy::Config config;
    std::map<juce::String, int> crashes;
    juce::StringArray events;
    juce::PropertiesFile* props = nullptr;
    std::atomic<bool> active { false };

    void refreshActive()
    {
        active = config.mode != IsolationPolicy::Mode::off && features::has (features::isolation);
    }
}

void IsolationPolicy::load (juce::PropertiesFile& p)
{
    const juce::ScopedLock sl (lock);
    props = &p;
    config.mode = (Mode) juce::jlimit (0, 2, p.getIntValue ("isoMode", p.getBoolValue ("isolatePlugins", false) ? 2 : 0));   // the old checkbox = all
    config.action = (CrashAction) juce::jlimit (0, 1, p.getIntValue ("isoAction", 0));
    config.autoUnstable = p.getBoolValue ("isoAutoUnstable", true);
    config.autoRestart = p.getBoolValue ("isoAutoRestart", true);
    config.maxRestarts = juce::jlimit (1, 99, p.getIntValue ("isoMaxRestarts", 5));
    config.windowMinutes = juce::jlimit (1, 240, p.getIntValue ("isoWindowMin", 10));
    config.notify = p.getBoolValue ("isoNotify", true);
    config.always = juce::StringArray::fromLines (p.getValue ("isoAlways"));
    config.never = juce::StringArray::fromLines (p.getValue ("isoNever"));
    config.always.removeEmptyStrings();
    config.never.removeEmptyStrings();

    crashes.clear();
    for (auto& line : juce::StringArray::fromLines (p.getValue ("isoCrashes")))
        if (const auto eq = line.lastIndexOfChar ('='); eq > 0)
            crashes[line.substring (0, eq)] = line.substring (eq + 1).getIntValue();
    refreshActive();
}

void IsolationPolicy::save (juce::PropertiesFile& p)
{
    const juce::ScopedLock sl (lock);
    p.setValue ("isoMode", (int) config.mode);
    p.setValue ("isoAction", (int) config.action);
    p.setValue ("isoAutoUnstable", config.autoUnstable);
    p.setValue ("isoAutoRestart", config.autoRestart);
    p.setValue ("isoMaxRestarts", config.maxRestarts);
    p.setValue ("isoWindowMin", config.windowMinutes);
    p.setValue ("isoNotify", config.notify);
    p.setValue ("isoAlways", config.always.joinIntoString ("\n"));
    p.setValue ("isoNever", config.never.joinIntoString ("\n"));
    juce::StringArray c;
    for (auto& [n, k] : crashes)
        if (k > 0) c.add (n + "=" + juce::String (k));
    p.setValue ("isoCrashes", c.joinIntoString ("\n"));
    p.removeValue ("isolatePlugins");
}

IsolationPolicy::Config IsolationPolicy::get()
{
    const juce::ScopedLock sl (lock);
    return config;
}

void IsolationPolicy::set (const Config& c)
{
    const juce::ScopedLock sl (lock);
    config = c;
    refreshActive();
    if (props != nullptr)
        save (*props);
}

bool IsolationPolicy::isActive() noexcept
{
    refreshActive();
    return active.load();
}

bool IsolationPolicy::shouldIsolate (const juce::PluginDescription& d, bool crashedOnLoad)
{
    if (! features::has (features::isolation))
        return false;

    const juce::ScopedLock sl (lock);
    if (config.mode == Mode::off)
        return false;
    if (config.never.contains (d.name, true))
        return false;
    if (config.mode == Mode::all || config.always.contains (d.name, true))
        return true;
    if (config.autoUnstable)
    {
        if (crashedOnLoad)
            return true;
        if (const auto it = crashes.find (d.name); it != crashes.end() && it->second > 0)
            return true;
    }
    return false;
}

void IsolationPolicy::noteCrash (const juce::String& plugin)
{
    {
        const juce::ScopedLock sl (lock);
        ++crashes[plugin];
        if (props != nullptr)
            save (*props);
    }
    logEvent ("CRASH  " + plugin + ": its process died");
}

int IsolationPolicy::crashCount (const juce::String& plugin)
{
    const juce::ScopedLock sl (lock);
    const auto it = crashes.find (plugin);
    return it != crashes.end() ? it->second : 0;
}

juce::StringArray IsolationPolicy::crashedPlugins()
{
    const juce::ScopedLock sl (lock);
    juce::StringArray n;
    for (auto& [k, v] : crashes)
        if (v > 0) n.add (k);
    return n;
}

void IsolationPolicy::forgetCrashes (const juce::String& plugin)
{
    const juce::ScopedLock sl (lock);
    crashes.erase (plugin);
    if (props != nullptr)
        save (*props);
}

juce::File IsolationPolicy::logFile()
{
    return PluginManager::getDataDirectory().getChildFile ("isolation.log");
}

std::atomic<int>& IsolationPolicy::eventCounter() noexcept
{
    static std::atomic<int> n { 0 };
    return n;
}

void IsolationPolicy::logEvent (const juce::String& text)
{
    juce::String line;
    {
        const juce::ScopedLock sl (lock);
        if (! config.notify)
            return;
        line = juce::Time::getCurrentTime().formatted ("%H:%M:%S") + "  " + text;
        events.add (line);
        while (events.size() > 40)
            events.remove (0);
    }
    eventCounter()++;

    auto f = logFile();
    if (f.getSize() > 512 * 1024)
        f.deleteFile();
    f.appendText (juce::Time::getCurrentTime().toISO8601 (true) + "  " + text + "\n");
}

juce::StringArray IsolationPolicy::recentEvents()
{
    const juce::ScopedLock sl (lock);
    return events;
}

} // namespace stagerack::sandbox
