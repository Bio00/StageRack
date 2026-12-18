#pragma once

#include <JuceHeader.h>

namespace stagerack::showmode
{

/**
    Show mode: one switch for "this Mac is on stage tonight". Every element is its own option
    (SETTINGS > Show mode), saved in StageRack.settings (show_*), and nothing here hides anything
    from the user. Only the "administrator rights" option asks for the Mac password (macOS dialog):

    - prevent system sleep: an IOKit power assertion (PreventSystemSleep: on mains power the Mac
      does not sleep even with the lid closed on an external display), released when Show mode ends;
    - keep the display on (PreventUserIdleDisplaySleep);
    - Time Machine: a running backup is stopped (`tmutil stopbackup`) and checked every 30 s while
      Show mode lasts. Without admin rights a backup that starts is stopped within 30 s, not prevented;
    - Spotlight: without admin rights StageRack only watches mds/mdworker and says when indexing is busy;
    - administrator rights (option, off by default): one password dialog at the start switches automatic
      Time Machine backups off (`tmutil disable`) and Spotlight indexing off (`mdutil -a -i off`);
      a second one at the end gives them back. What was changed is written to show-admin.flag, so
      if the dialog is cancelled or the app dies the end of the next Show mode still restores it
      (and the warnings say so meanwhile). STAGERACK_SHOW_ADMIN_DRY=1 prints the commands instead;
    - Wi-Fi: turned off with `networksetup` only after the user confirmed the question that
      appears when Show mode starts; turned back on at the end (and at the next start, if the
      app died meanwhile: show-wifi-off.flag in the data folder);
    - Bluetooth, notifications / Focus: macOS has no command for them: buttons open the right
      System Settings page;
    - reopen the audio interface when it comes back: DeviceGuard does it; the option can switch
      it off (the audio then waits for the user).
    App Nap and idle sleep are always off while StageRack runs (SystemHealth::beginLiveActivity).
*/
struct Options
{
    bool preventSleep    = true;
    bool keepDisplayOn   = true;
    bool stopTimeMachine = true;
    bool watchSpotlight  = true;
    bool wifiOff         = false;
    bool useAdmin        = false;   // ask for the Mac password: Time Machine and Spotlight really off during Show mode
    bool startWithApp    = false;   // Show mode on at every launch (never turns Wi-Fi off by itself)
    bool reopenAudio     = true;    // reopen the interface when it reconnects (always applies, Show mode or not)

    static Options load (juce::PropertiesFile&);
    void save (juce::PropertiesFile&) const;
};

class Controller final : private juce::Thread
{
public:
    static Controller& get();

    bool isActive() const noexcept   { return active.load(); }

    /** Starts Show mode with these options. `wifiConfirmed`: the user said yes to turning Wi-Fi off. */
    void activate (const Options&, bool wifiConfirmed, const juce::File& dataDir, bool resumed = false);
    /** Ends it and gives back what was taken (assertions, Wi-Fi). Also called when the app quits. */
    void deactivate();

    /** Start-up: Wi-Fi left off by a Show mode that did not end (crash): turn it back on. */
    static void restoreLeftovers (const juce::File& dataDir);

    /** The app was reopened by the crash guardian: was Show mode on when it died? (show-active.flag) */
    static bool wasActiveBeforeCrash (const juce::File& dataDir);

    /** What is on right now, one line each ("Sleep prevented", ...). Thread-safe, cheap. */
    juce::StringArray summary() const;

    /** Things worth a look right now ("Time Machine backup running", "Spotlight indexing busy"). */
    juce::StringArray warnings() const;

    /** Opens the System Settings page: "bluetooth", "focus", "spotlight", "wifi". */
    static void openSettingsPage (const juce::String& which);

    /** Wi-Fi interface name (en0...), empty if the Mac has none. */
    static juce::String wifiDevice();

private:
    Controller() : juce::Thread ("ShowMode") {}
    void run() override;
    void pollOnce();
    void adminStart();      // controller thread: password dialog, switches things off
    void adminRestore();    // controller thread (or caller when ending): gives them back
    std::atomic<bool> adminPending { false };
    juce::String adminLine;

    std::atomic<bool> active { false };
    Options options;
    juce::File dataDir;
    mutable juce::CriticalSection lock;
    juce::StringArray lines, warns;
    bool wifiTurnedOff = false;
    int backupsStopped = 0;
    unsigned int sleepId = 0, displayId = 0;
};

} // namespace stagerack::showmode
