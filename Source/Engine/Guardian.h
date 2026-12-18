#pragma once

#include <JuceHeader.h>
#include <cstring>

namespace stagerack::guardian
{

/**
    Automatic restart after a crash.

    A tiny helper process (this same executable started with --srk-guardian, handled in main()
    before any AppKit/JUCE code, so it has no Dock icon and costs nothing: it sleeps in read())
    watches a pipe whose other end only the app holds:
    - the app dies for any reason  -> the pipe closes (EOF) -> the guardian knows;
    - a normal quit sends 'C' at the START of shutdown() -> EOF after 'C' is not a crash, even if
      the plugins then crash or hang while being destroyed (the 5 s quit watchdog included);
    - changing the settings sends 'D' (disarm) and starts a new guardian with the new values.
    SIGTERM/SIGINT/SIGHUP (kill, Ctrl-C, logout) count as a deliberate stop; SIGKILL (Force Quit)
    is indistinguishable from a crash and reopens the app, like a crash.

    After a crash the guardian waits `delaySeconds`, then (unless another StageRack is already
    running) reopens the app through LaunchServices (`open -n`, so the microphone permission and
    the Dock behave as for a double click) with --srk-restarted=on|stopped. The app then restores
    the autosave without asking and, when "stopped", leaves the audio device closed until the
    user starts it (Audio menu > Start audio).
    The crash counter lives in the guardian (guardian-crashes.txt): `maxCrashes` crashes within
    `windowMinutes` minutes -> restart with the engine stopped; twice that many -> give up.
    Every crash is written to crashes.log (with the macOS crash report found for it).

    The app's own settings: StageRack.settings, keys guardian_*.
*/
inline constexpr const char* childArgument      = "--srk-guardian";
inline constexpr const char* restartedArgument  = "--srk-restarted";   // =on | =stopped
inline constexpr const char* fakeAppArgument    = "--guardian-fake-app"; // test only

struct Settings
{
    bool enabled      = true;
    int  delaySeconds = 3;      // wait before reopening
    bool engineOn     = true;   // reopen with the audio running (false: always with the engine stopped)
    int  maxCrashes   = 3;      // this many crashes ...
    int  windowMinutes = 2;     // ... within this many minutes: reopen with the engine stopped
    bool notify       = true;   // macOS notification when the app was reopened
    bool writeLog     = true;   // crashes.log in the data folder

    static Settings load (juce::PropertiesFile&);
    void save (juce::PropertiesFile&) const;
    void clamp();
};

/** main(): true if this command-line argument starts the guardian child. */
inline bool isChildArgument (const char* a) noexcept   { return std::strcmp (a, childArgument) == 0; }

/** The guardian child process: never returns. Pure POSIX (no JUCE, no AppKit). */
[[noreturn]] void runChild (int argc, char** argv);

/** How this run was started: by the guardian after a crash? */
enum class Restart { none, engineOn, engineStopped };
Restart restartKind (const juce::StringArray& commandLine);
Restart restartKind();                       // of this process (set from argv by init())
void init (const juce::StringArray& commandLine);
inline bool wasRestarted()                   { return restartKind() != Restart::none; }

juce::File crashLogFile (const juce::File& dataDir);   // <data folder>/crashes.log

/** App side of the pipe. One per process; message thread. */
class Link
{
public:
    static Link& get();

    /** (Re)arms the guardian for these settings, or disarms it. Safe to call at any time. */
    void configure (const Settings&, const juce::File& dataDir);

    /** The user asked to quit (or a signal asked to stop): a closing pipe is no crash from now on. */
    void markCleanQuit() noexcept;

    bool isArmed() const noexcept   { return writeFd >= 0; }

    /** configure() does nothing until the process says it is the real app (MainComponent::startOps)
        or a test fake: a CLI tool or a render must never arm a guardian (its _Exit would look like a crash). */
    void allowArming() noexcept     { allowed = true; }

    /** Tests: where the relaunch goes (the fake app instead of `open`). */
    juce::File testRelaunchExecutable;

private:
    void disarm();
    int writeFd = -1;
    bool allowed = false;
    int guardianPid = 0;
};

/** One line for the Settings page: what the guardian does with the current values. */
juce::String describe (const Settings&);

} // namespace stagerack::guardian
