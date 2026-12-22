#pragma once

#include <JuceHeader.h>

namespace stagerack
{

/**
    The two SETTINGS pages about running on stage: "Crash restart" (Guardian.h) and "Show mode"
    (ShowMode.h). Each is one component with its own layout, hosted by SettingsContent like the
    audio device panel. MainComponent fills in the hooks.
*/
struct OpsHooks
{
    std::function<void()> toggleShowMode;       // asks (Wi-Fi...) and switches Show mode on/off
    std::function<void()> settingsChanged;   // apply what acts at once (crash guardian, reopen the interface)
    static OpsHooks& get() { static OpsHooks h; return h; }
};

class CrashRestartPanel final : public juce::Component
{
public:
    explicit CrashRestartPanel (juce::PropertiesFile&);
    int layoutFor (int width);
    void resized() override   { layoutFor (getWidth()); }
    void lookAndFeelChanged() override;
    void visibilityChanged() override;

private:
    void changed();
    void refresh();

    juce::PropertiesFile& props;
    juce::Label title, note, summaryLabel, delayLabel, maxLabel, windowLabel, lastLine;
    juce::ToggleButton enabled, engineOn, notify, writeLog;
    juce::ComboBox delay, maxCrashes, window;
    juce::TextButton openLog { "Open crash log" };
};

class ShowModePanel final : public juce::Component, private juce::Timer
{
public:
    explicit ShowModePanel (juce::PropertiesFile&);
    ~ShowModePanel() override { stopTimer(); }
    int layoutFor (int width);
    void resized() override   { layoutFor (getWidth()); }
    void lookAndFeelChanged() override;
    void visibilityChanged() override;

private:
    void changed();
    void timerCallback() override;

    juce::PropertiesFile& props;
    juce::Label title, note, status, manualTitle, manualNote;
    juce::ToggleButton preventSleep, keepDisplay, timeMachine, spotlight, admin, askTouchId, wifi, startWithApp, reopenAudio;
    juce::TextButton permission { "Don't ask for the password again..." }, diskAccess { "Full Disk Access settings" };
    juce::Label permissionNote, touchNote, wifiChoiceLabel;
    juce::ComboBox wifiChoice;
    bool permissionBusy = false;
    juce::String permissionError;
    void refreshPermission();
    juce::Label sleepNote, tmNote, spotNote, adminNote, wifiNote, reopenNote;
    juce::TextButton toggle { "START SHOW MODE" }, bluetooth { "Bluetooth settings" }, focus { "Notifications / Focus" }, spotlightSettings { "Spotlight settings" };
    juce::String shownStatus;
};

} // namespace stagerack
