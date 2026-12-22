#import <Foundation/Foundation.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#import <LocalAuthentication/LocalAuthentication.h>
#include "ShowMode.h"
#include "SpawnedProcess.h"

namespace stagerack::showmode
{

//==============================================================================
Options Options::load (juce::PropertiesFile& p)
{
    Options o;
    o.preventSleep    = p.getBoolValue ("show_preventSleep", o.preventSleep);
    o.keepDisplayOn   = p.getBoolValue ("show_keepDisplayOn", o.keepDisplayOn);
    o.stopTimeMachine = p.getBoolValue ("show_stopTimeMachine", o.stopTimeMachine);
    o.watchSpotlight  = p.getBoolValue ("show_watchSpotlight", o.watchSpotlight);
    o.wifiOff         = p.getBoolValue ("show_wifiOff", o.wifiOff);
    o.useAdmin        = p.getBoolValue ("show_useAdmin", o.useAdmin);
    o.startWithApp    = p.getBoolValue ("show_startWithApp", o.startWithApp);
    o.reopenAudio     = p.getBoolValue ("show_reopenAudio", o.reopenAudio);
    o.askTouchId      = p.getBoolValue ("show_askTouchId", o.askTouchId);
    o.wifiChoice      = juce::jlimit (0, 2, p.getIntValue ("show_wifiChoice", o.wifiChoice));
    return o;
}

void Options::save (juce::PropertiesFile& p) const
{
    p.setValue ("show_preventSleep", preventSleep);
    p.setValue ("show_keepDisplayOn", keepDisplayOn);
    p.setValue ("show_stopTimeMachine", stopTimeMachine);
    p.setValue ("show_watchSpotlight", watchSpotlight);
    p.setValue ("show_wifiOff", wifiOff);
    p.setValue ("show_useAdmin", useAdmin);
    p.setValue ("show_startWithApp", startWithApp);
    p.setValue ("show_reopenAudio", reopenAudio);
    p.setValue ("show_askTouchId", askTouchId);
    p.setValue ("show_wifiChoice", wifiChoice);
}

//==============================================================================
static juce::String runTool (const juce::StringArray& cmd, int timeoutMs = 4000)
{
    SpawnedProcess p;

    if (! p.start (cmd, SpawnedProcess::wantStdOut))
        return {};

    const auto out = p.readAllProcessOutput();
    p.waitForProcessToFinish (timeoutMs);
    return out;
}

juce::String Controller::wifiDevice()
{
    // "Hardware Port: Wi-Fi\nDevice: en0\n..."
    const auto lines = juce::StringArray::fromLines (runTool ({ "/usr/sbin/networksetup", "-listallhardwareports" }));

    for (int i = 0; i + 1 < lines.size(); ++i)
        if (lines[i].startsWith ("Hardware Port:") && (lines[i].containsIgnoreCase ("Wi-Fi") || lines[i].containsIgnoreCase ("AirPort")))
            return lines[i + 1].fromFirstOccurrenceOf ("Device:", false, false).trim();

    return {};
}

static bool wifiIsOn (const juce::String& dev)
{
    return dev.isNotEmpty() && runTool ({ "/usr/sbin/networksetup", "-getairportpower", dev }).containsIgnoreCase (": On");
}

static void setWifi (const juce::String& dev, bool on)
{
    if (dev.isNotEmpty())
        runTool ({ "/usr/sbin/networksetup", "-setairportpower", dev, on ? "on" : "off" });
}

//==============================================================================
// Administrator rights: one macOS password dialog (osascript "with administrator privileges"). Fixed
// commands only, nothing is built from outside input.
static bool adminDry() { return juce::SystemStats::getEnvironmentVariable ("STAGERACK_SHOW_ADMIN_DRY", {}).isNotEmpty(); }

struct AdminResult { bool asked = false;   // the dialog was answered (password accepted)
                     bool tmOk = true, mdsOk = true; juce::String error; };

static const char* const permissionFile = "/private/etc/sudoers.d/stagerack-showmode";

/** Runs a fixed shell line as root after the macOS password dialog. False: not run (why is in `out`). */
static bool runWithPassword (const juce::String& sh, const juce::String& prompt, juce::String& out)
{
    const auto script = "do shell script \"" + sh + "\" with administrator privileges with prompt \"" + prompt + "\"";
    SpawnedProcess p;

    if (! p.start ({ "/usr/bin/osascript", "-e", script }, SpawnedProcess::wantStdOut | SpawnedProcess::wantStdErr))
    {
        out = "osascript did not start";
        return false;
    }

    out = p.readAllProcessOutput();
    p.waitForProcessToFinish (120000);   // the dialog stays until the user answers

    if (p.getExitCode() == 0)
        return true;

    out = out.contains ("-128") ? "dialog cancelled" : out.trim().upToFirstOccurrenceOf ("\n", false, false).substring (0, 120);
    return false;
}

/** With the remembered permission: no dialog. False if sudo still wants a password (rule gone or not ours). */
static bool runWithPermission (const juce::String& tool, const juce::StringArray& args, juce::String& out, int& code)
{
    juce::StringArray cmd { "/usr/bin/sudo", "-n", tool };
    cmd.addArray (args);
    SpawnedProcess p;

    if (! p.start (cmd, SpawnedProcess::wantStdOut | SpawnedProcess::wantStdErr))
        return false;

    out = p.readAllProcessOutput();
    p.waitForProcessToFinish (20000);
    code = (int) p.getExitCode();
    return ! out.startsWith ("sudo:");
}

/** Each command reports its own exit code ("RC:<name>:<n>") so that a command that fails (Full Disk
    Access, an unknown volume...) is not mistaken for a refused password. */
static AdminResult runAdmin (bool tm, bool mds, bool on)
{
    AdminResult r;
    juce::String sh;

    if (tm)   sh += juce::String ("(/usr/bin/tmutil ") + (on ? "enable" : "disable") + ") 2>&1; echo RC:tm:$?; ";
    if (mds)  sh += juce::String ("(/usr/bin/mdutil -a -i ") + (on ? "on" : "off") + ") 2>&1; echo RC:mds:$?; ";

    if (adminDry())
    {
        juce::Logger::writeToLog ("[show admin dry] " + sh);
        r.asked = true;
        return r;
    }

    juce::String out;
    bool done = false;

    if (Controller::permissionInstalled())
    {
        done = true;
        juce::String text;
        int code = 0;

        if (tm)
        {
            done = runWithPermission ("/usr/bin/tmutil", { on ? "enable" : "disable" }, text, code);
            out << text << "\nRC:tm:" << code << "\n";
        }

        if (done && mds)
        {
            done = runWithPermission ("/usr/bin/mdutil", { "-a", "-i", on ? "on" : "off" }, text, code);
            out << text << "\nRC:mds:" << code << "\n";
        }
    }

    if (! done && ! runWithPassword (sh, "StageRack Show mode needs your password to switch Time Machine and Spotlight "
                                             + juce::String (on ? "back on." : "off for the show."), out))
    {
        r.error = out;
        return r;
    }

    r.asked = true;
    r.tmOk  = ! tm  || out.contains ("RC:tm:0");
    r.mdsOk = ! mds || out.contains ("RC:mds:0");

    if (! (r.tmOk && r.mdsOk))
        for (auto& l : juce::StringArray::fromLines (out))
            if (! l.startsWith ("RC:") && l.trim().isNotEmpty() && r.error.isEmpty())
                r.error = l.trim().substring (0, 140);   // the first message the tool printed

    return r;
}

bool Controller::permissionInstalled()
{
    return juce::File (permissionFile).existsAsFile();
}

juce::String Controller::permissionRule (const juce::String& user)
{
    if (user.isEmpty() || user.startsWithChar ('-')
         || ! user.containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"))
        return {};

    return user + " ALL=(root) NOPASSWD: /usr/bin/tmutil disable, /usr/bin/tmutil enable, "
                  "/usr/bin/mdutil -a -i off, /usr/bin/mdutil -a -i on";
}

juce::String Controller::setPermission (bool install)
{
    juce::String sh;

    if (install)
    {
        const auto rule = permissionRule (juce::SystemStats::getLogonName());

        if (rule.isEmpty())
            return "this user name cannot be written in a sudo rule";

        // checked with visudo before it gets in place: a broken file there would break sudo for the whole Mac
        sh = "grep -Eq '^[#@]includedir +(/private)?/etc/sudoers.d' /etc/sudoers || { echo sudoers.d is not read on this Mac >&2; exit 3; }; "
             "t=$(mktemp /private/tmp/stagerack.XXXXXX) || exit 4; echo '" + rule + "' > $t; "
             "/usr/sbin/visudo -cf $t >/dev/null && /bin/mkdir -p /private/etc/sudoers.d && /usr/bin/install -o root -g wheel -m 0440 $t "
             + juce::String (permissionFile) + "; r=$?; /bin/rm -f $t; exit $r";
    }
    else
        sh = "/bin/rm -f " + juce::String (permissionFile);

    if (adminDry())
    {
        juce::Logger::writeToLog ("[show admin dry] " + sh);
        return {};
    }

    juce::String out;
    const bool ran = runWithPassword (sh, install ? "StageRack asks once, to switch Time Machine and Spotlight in Show mode without a password from now on."
                                                  : "StageRack removes its permission to switch Time Machine and Spotlight without a password.", out);
    return ran ? juce::String() : out;
}

void Controller::confirmUser (const juce::String& reason, std::function<void (bool)> then)
{
    LAContext* context = [[LAContext alloc] init];   // released in the reply (no ARC here)

    [context evaluatePolicy: LAPolicyDeviceOwnerAuthentication
            localizedReason: [NSString stringWithUTF8String: reason.toRawUTF8()]
                      reply: ^(BOOL ok, NSError*)
                             {
                                 const bool accepted = ok;
                                 auto done = then;
                                 juce::MessageManager::callAsync ([done, accepted] { done (accepted); });
                                 [context release];
                             }];
}

static bool timeMachineAuto()
{
    return runTool ({ "/usr/bin/defaults", "read", "/Library/Preferences/com.apple.TimeMachine", "AutoBackup" }).trim() == "1";
}

static bool spotlightOn()
{
    return runTool ({ "/usr/bin/mdutil", "-s", "/" }).containsIgnoreCase ("Indexing enabled");
}

void Controller::adminStart()
{
    const juce::ScopedLock admin (adminLock);

    if (! active.load())
        return;   // switched off before this thread got here: nothing to switch off

    const auto flag = dataDir.getChildFile ("show-admin.flag");
    const bool tm = timeMachineAuto(), mds = spotlightOn();
    juce::String line;

    if (! tm && ! mds)
        line = "Administrator rights: Time Machine and Spotlight were already off, nothing to do";
    else
    {
        flag.replaceWithText (juce::String (tm ? "tm," : "") + (mds ? "mds" : ""));   // before: a crash in the middle must not lose it
        const auto r = runAdmin (tm, mds, false);

        if (! r.asked)
        {
            flag.deleteFile();
            line = "Administrator rights: no password (" + r.error + "), Time Machine and Spotlight left as they are";
        }
        else
        {
            juce::StringArray kept;   // only what really switched off is given back at the end
            if (tm && r.tmOk)    kept.add ("tm");
            if (mds && r.mdsOk)  kept.add ("mds");

            if (kept.isEmpty()) flag.deleteFile(); else flag.replaceWithText (kept.joinIntoString (","));

            juce::StringArray what;
            if (tm)   what.add (r.tmOk  ? "Time Machine off" : "Time Machine FAILED");
            if (mds)  what.add (r.mdsOk ? "Spotlight indexing off" : "Spotlight FAILED");
            line = "Administrator rights: " + what.joinIntoString (", ") + (r.error.isNotEmpty() ? " (" + r.error + ")" : juce::String());
        }
    }

    const juce::ScopedLock sl (lock);
    adminLine = line;

    for (int i = lines.size(); --i >= 0;)
        if (lines[i].startsWith ("Administrator rights: waiting"))
            lines.remove (i);

    lines.add (line);
}

void Controller::adminRestore()
{
    const juce::ScopedLock admin (adminLock);   // waits for a switch-off still running, then undoes it
    const auto flag = dataDir.getChildFile ("show-admin.flag");

    if (! flag.existsAsFile())
        return;

    const auto todo = juce::StringArray::fromTokens (flag.loadFileAsString().trim(), ",", {});
    const bool tm = todo.contains ("tm"), mds = todo.contains ("mds");

    if (! tm && ! mds)
    {
        flag.deleteFile();
        return;
    }

    const auto r = runAdmin (tm, mds, true);

    if (r.asked && r.tmOk && r.mdsOk)
        flag.deleteFile();   // else it stays: the end of the next Show mode tries again, and warnings() says so
}

Controller& Controller::get()
{
    static Controller c;
    return c;
}

bool Controller::wasActiveBeforeCrash (const juce::File& dir)
{
    return dir.getChildFile ("show-active.flag").existsAsFile();
}

void Controller::restoreLeftovers (const juce::File& dir)
{
    dir.getChildFile ("show-active.flag").deleteFile();
    const auto flag = dir.getChildFile ("show-wifi-off.flag");

    if (flag.existsAsFile())
    {
        setWifi (flag.loadFileAsString().trim(), true);   // the Show mode that turned it off did not get to end
        flag.deleteFile();
    }
}

void Controller::openSettingsPage (const juce::String& which)
{
    const char* url = which == "disk"      ? "x-apple.systempreferences:com.apple.preference.security?Privacy_AllFiles"
                    : which == "bluetooth" ? "x-apple.systempreferences:com.apple.BluetoothSettings"
                    : which == "focus"     ? "x-apple.systempreferences:com.apple.Focus-Settings.extension"
                    : which == "spotlight" ? "x-apple.systempreferences:com.apple.Spotlight-Settings.extension"
                                           : "x-apple.systempreferences:com.apple.wifi-settings-extension";
    juce::URL (url).launchInDefaultBrowser();
}

//==============================================================================
void Controller::activate (const Options& o, bool wifiConfirmed, const juce::File& dir, bool resumed)
{
    if (active.load())
        deactivate();

    {
        const juce::ScopedLock sl (lock);
        options = o;
    }

    dataDir = dir;
    dataDir.getChildFile ("show-active.flag").replaceWithText ("1");   // a crash leaves it: the guardian's restart resumes Show mode
    adminLine = {};
    juce::StringArray l;

    if (o.preventSleep)
    {
        IOPMAssertionID id = 0;
        if (IOPMAssertionCreateWithName (kIOPMAssertionTypePreventSystemSleep, kIOPMAssertionLevelOn, CFSTR ("StageRack Show mode"), &id) == kIOReturnSuccess)
        {
            sleepId = id;
            l.add ("The Mac will not sleep (on mains power)");
        }
        else
            l.add ("Sleep prevention FAILED");
    }

    if (o.keepDisplayOn)
    {
        IOPMAssertionID id = 0;
        if (IOPMAssertionCreateWithName (kIOPMAssertionTypePreventUserIdleDisplaySleep, kIOPMAssertionLevelOn, CFSTR ("StageRack Show mode"), &id) == kIOReturnSuccess)
        {
            displayId = id;
            l.add ("The display stays on");
        }
        else
            l.add ("Display wake lock FAILED");
    }

    if (o.stopTimeMachine)   l.add ("Time Machine: a running backup is stopped (checked every 30 s)");
    if (o.watchSpotlight)    l.add ("Spotlight: watching for indexing" + juce::String (o.useAdmin ? "" : " (cannot be stopped without admin rights)"));
    if (o.useAdmin)          l.add ("Administrator rights: waiting for macOS...");

    if (resumed && dataDir.getChildFile ("show-wifi-off.flag").existsAsFile())
    {
        wifiTurnedOff = true;   // still off from before the crash: back on when this Show mode ends
        l.add ("Wi-Fi stays off (kept from before the restart), back on when Show mode ends");
    }
    else if (o.wifiOff && wifiConfirmed)
    {
        const auto dev = wifiDevice();

        if (dev.isNotEmpty() && wifiIsOn (dev))
        {
            dataDir.getChildFile ("show-wifi-off.flag").replaceWithText (dev);   // so a crash cannot leave the Mac offline
            setWifi (dev, false);

            if (wifiIsOn (dev))   // networksetup may refuse for this account
            {
                dataDir.getChildFile ("show-wifi-off.flag").deleteFile();
                l.add ("Wi-Fi could NOT be turned off (macOS refused)");
            }
            else
            {
                wifiTurnedOff = true;
                l.add ("Wi-Fi is off (" + dev + "), back on when Show mode ends");
            }
        }
        else
            l.add (dev.isEmpty() ? "Wi-Fi: no Wi-Fi interface found" : "Wi-Fi was already off");
    }
    else if (o.wifiOff)
        l.add ("Wi-Fi left on (not confirmed)");

    {
        const juce::ScopedLock sl (lock);
        lines = l;
        warns.clear();
        backupsStopped = 0;
    }

    active = true;
    adminPending = o.useAdmin;   // the dialog runs on the controller thread: the window does not freeze

    if (! isThreadRunning())
        startThread (juce::Thread::Priority::low);
    else
        notify();
}

void Controller::deactivate()
{
    if (! active.exchange (false))
        return;

    dataDir.getChildFile ("show-active.flag").deleteFile();

    if (sleepId != 0)   { IOPMAssertionRelease (sleepId);   sleepId = 0; }
    if (displayId != 0) { IOPMAssertionRelease (displayId); displayId = 0; }

    if (wifiTurnedOff)
    {
        wifiTurnedOff = false;
        restoreLeftovers (dataDir);
    }

    adminPending = false;
    adminRestore();

    const juce::ScopedLock sl (lock);
    lines.clear();
    warns.clear();
}

juce::StringArray Controller::summary() const
{
    const juce::ScopedLock sl (lock);
    auto s = lines;
    if (backupsStopped > 0)
        s.add ("Time Machine backups stopped so far: " + juce::String (backupsStopped));
    return s;
}

juce::StringArray Controller::warnings() const
{
    auto w = [this] { const juce::ScopedLock sl (lock); return warns; }();

    if (dataDir.getChildFile ("show-admin.flag").existsAsFile() && ! active.load())
        w.add ("Time Machine / Spotlight were left off by a Show mode: they come back at the end of the next one");

    return w;
}

//==============================================================================
void Controller::run()
{
    while (! threadShouldExit())
    {
        if (adminPending.exchange (false))
            adminStart();

        if (active.load())
            pollOnce();

        wait (30000);   // notify() wakes it earlier
    }
}

void Controller::pollOnce()
{
    Options options;
    {
        const juce::ScopedLock sl (lock);
        options = this->options;
    }

    juce::StringArray w;
    int stopped = 0;

    if (options.stopTimeMachine)
    {
        if (runTool ({ "/usr/bin/tmutil", "status" }).contains ("Running = 1"))
        {
            runTool ({ "/usr/bin/tmutil", "stopbackup" });
            const bool still = runTool ({ "/usr/bin/tmutil", "status" }).contains ("Running = 1");
            if (still) w.add ("Time Machine backup is running and could not be stopped");
            else ++stopped;
        }
    }

    if (options.watchSpotlight)
    {
        // %CPU of mds_stores / mdworker: indexing in earnest takes tens of percent of a core
        double cpu = 0.0;
        for (auto& l : juce::StringArray::fromLines (runTool ({ "/bin/ps", "-axo", "%cpu=,comm=" })))
            if (l.contains ("mds_stores") || l.contains ("mdworker"))
                cpu += l.trim().upToFirstOccurrenceOf (" ", false, false).getDoubleValue();

        if (cpu > 25.0)
            w.add ("Spotlight is indexing (" + juce::String (juce::roundToInt (cpu)) + "% of a core)");
    }

    const juce::ScopedLock sl (lock);
    warns = w;
    backupsStopped += stopped;
}

} // namespace stagerack::showmode
