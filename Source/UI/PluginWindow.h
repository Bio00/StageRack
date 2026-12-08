#pragma once

#include <JuceHeader.h>

namespace stagerack
{

class Session;

/** Floating window holding a plugin editor (or a generic editor if the plugin has none),
    under a thin bar: the tempo this plugin follows, its sidechain (when it has one) and,
    top right, ON TOP (always above the other windows; such a window also stays open when
    another plugin is opened). */
class PluginWindow final : public juce::DocumentWindow,
                           private juce::Timer
{
public:
    PluginWindow (juce::AudioPluginInstance&, const juce::String& title, bool activate = true);
    ~PluginWindow() override;

    juce::AudioPluginInstance& getPlugin() noexcept { return plugin; }
    void closeButtonPressed() override;

    /** One window per plugin; brings it to the front if already open. With closeOthers on,
        the other windows (not ON TOP) close: one plugin at a time. */
    static void show (juce::AudioPluginInstance&, const juce::String& title);
    static void closeFor (juce::AudioPluginInstance*);
    /** Moves an open editor window from one instance to another (same place, no focus steal). */
    static void replace (juce::AudioPluginInstance* oldOne, juce::AudioPluginInstance* newOne);
    static void closeAll();

    /** The session the bar works on (tempos, inputs, sidechain); null = no bar (tests). */
    static void setSession (Session*);
    /** Opening a plugin closes the other plugin windows (SETTINGS > Appearance, default on). */
    static inline bool closeOthers = true;

    bool isPinned() const noexcept;

    /** Closes the floating window of p only (the mini-view picture stays): the Rack window embeds
        the editor instead (a plugin has one editor at a time). */
    static void closeWindowFor (const juce::AudioPluginInstance*);
    static bool isOpenFor (const juce::AudioPluginInstance*);

    /** Called before a window takes the editor of a plugin, before a plugin is deleted or replaced
        (its argument), and with nullptr before all plugins go (new session): whoever embeds an
        editor elsewhere (the Rack window) must give it back right then. */
    static inline std::function<void (const juce::AudioPluginInstance*)> onEditorNeeded;

private:
    class Content;
    void timerCallback() override;       // refreshes the slot thumbnail while the window is open
    void captureThumbnail();

    juce::AudioPluginInstance& plugin;
    Content* content = nullptr;
    static juce::OwnedArray<PluginWindow>& windows();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginWindow)
};

} // namespace stagerack
