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
    int  wifiChoice      = 0;       // the Wi-Fi question: 0 = ask every time, 1 = turn it off, 2 = keep it on
    bool useAdmin        = false;   // ask for the Mac password: Time Machine and Spotlight really off during Show mode
    bool startWithApp    = false;   // Show mode on at every launch (never turns Wi-Fi off by itself)
    bool askTouchId      = false;   // Touch ID (or the password) before Show mode is switched on or off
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

    //==============================================================================
    // "Don't ask for the password every time": a sudoers rule that lets this user run exactly the four
    // commands of the administrator option without a password. Installed and removed only on request,
    // with one macOS password dialog; it does not depend on the app's signature, so updates keep it.

    static bool permissionInstalled();

    /** The rule for this user; empty if the name has characters a sudoers file should not get. */
    static juce::String permissionRule (const juce::String& user);

    /** Blocks until the password dialog is answered (not on the message thread). Empty = done, else why not. */
    static juce::String setPermission (bool install);

    /** Touch ID, or the Mac password where there is none. The answer comes on the message thread. */
    static void confirmUser (const juce::String& reason, std::function<void (bool)>);

    /** Opens the System Settings page: "bluetooth", "focus", "spotlight", "wifi", "disk" (Full Disk Access). */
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
    juce::CriticalSection adminLock;   // switching off and giving back never overlap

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
