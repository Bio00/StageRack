#pragma once

#include <JuceHeader.h>

namespace stagerack
{

/** Floating window holding a plugin editor (or a generic editor if the plugin has none). */
class PluginWindow final : public juce::DocumentWindow,
                           private juce::Timer
{
public:
    PluginWindow (juce::AudioPluginInstance&, const juce::String& title, bool activate = true);
    ~PluginWindow() override;

    juce::AudioPluginInstance& getPlugin() noexcept { return plugin; }
    void closeButtonPressed() override;

    /** One window per plugin; toggles it if already open. */
    static void show (juce::AudioPluginInstance&, const juce::String& title);
    static void closeFor (juce::AudioPluginInstance*);
    /** Moves an open editor window from one instance to another (same place, no focus steal). */
    static void replace (juce::AudioPluginInstance* oldOne, juce::AudioPluginInstance* newOne);
    static void closeAll();

    /** Closes the floating window of p only (the mini-view picture stays): the Rack window embeds
        the editor instead (a plugin has one editor at a time). */
    static void closeWindowFor (const juce::AudioPluginInstance*);
    static bool isOpenFor (const juce::AudioPluginInstance*);

    /** Called before a window takes the editor of a plugin, before a plugin is deleted or replaced
        (its argument), and with nullptr before all plugins go (new session): whoever embeds an
        editor elsewhere (the Rack window) must give it back right then. */
    static inline std::function<void (const juce::AudioPluginInstance*)> onEditorNeeded;

private:
    void timerCallback() override;       // refreshes the slot thumbnail while the window is open
    void captureThumbnail();

    juce::AudioPluginInstance& plugin;
    static juce::OwnedArray<PluginWindow>& windows();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginWindow)
};

} // namespace stagerack
