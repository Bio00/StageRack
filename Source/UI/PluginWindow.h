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
