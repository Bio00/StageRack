#pragma once

#include <JuceHeader.h>
#include "Engine/Guardian.h"
#include <csignal>
#include <unistd.h>

/**
    --guardian-test: the crash guardian, end to end, with a fake app (this same executable in
    --guardian-fake-app mode) in a throw-away data folder; the real app and its data are never
    touched. A real crash (kill -SEGV) must reopen the app with the audio running; a normal stop
    (SIGTERM, which the app treats as a quit) must not; repeated crashes must reopen with the
    audio stopped, and finally give up. Takes about 40 s. Exit code 0 = all passed.
*/
namespace stagerack
{

inline int runFakeApp (const juce::StringArray& args)
{
    const juce::File dir (args[args.indexOf (guardian::fakeAppArgument) + 1]);
    guardian::init (args);

    guardian::Settings s;
    s.delaySeconds = 1; s.maxCrashes = 3; s.windowMinutes = 2; s.notify = false;
    guardian::Link::get().testRelaunchExecutable = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    guardian::Link::get().allowArming();
    guardian::Link::get().configure (s, dir);

    const auto mode = guardian::restartKind() == guardian::Restart::none ? "fresh"
                    : guardian::restartKind() == guardian::Restart::engineStopped ? "stopped" : "on";
    dir.getChildFile ("started-" + juce::String ((int) getpid()) + ".txt")
       .replaceWithText (juce::String ((int) getpid()) + " " + mode + " armed=" + juce::String (guardian::Link::get().isArmed() ? 1 : 0));

    signal (SIGUSR1, [] (int) { guardian::Link::get().markCleanQuit(); std::_Exit (0); });   // the normal-quit path
    return 0;   // the message loop keeps the process alive
}

class GuardianTest
{
public:
    int run()
    {
        dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("srk-guardian-test-" + juce::String (juce::Random().nextInt (100000)));
        dir.createDirectory();
        exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
        std::printf ("guardian test, folder %s\n", dir.getFullPathName().toRawUTF8());

        // 1. a crash reopens the app, audio running
        launchFake();
        auto a = waitForStarts (1, 10);
        check (a.size() == 1 && a[0].armed, "fake app started and armed its guardian");
        std::this_thread::sleep_for (std::chrono::milliseconds (500));
        kill (a[0].pid, SIGSEGV);
        auto b = waitForStarts (2, 20);
        check (b.size() == 2 && b[1].mode == "on", "kill -SEGV: reopened with the audio running");
        check (b.size() == 2 && b[1].armed, "the reopened app has a guardian again");
        check (waitLog ("restarted with the audio running"), "crashes.log has the crash");

        // 2. a deliberate stop does not reopen
        if (b.size() == 2)
        {
            kill (b[1].pid, SIGTERM);
            std::this_thread::sleep_for (std::chrono::seconds (6));
            check (getStarts().size() == 2, "SIGTERM (normal stop): not reopened");
        }

        // 3. the normal quit path (clean byte, then the process goes)
        dir.getChildFile ("guardian-crashes.txt").deleteFile();
        launchFake();
        auto c = waitForStarts (3, 10);
        if (c.size() == 3)
        {
            std::this_thread::sleep_for (std::chrono::milliseconds (500));
            kill (c[2].pid, SIGUSR1);
            std::this_thread::sleep_for (std::chrono::seconds (6));
            check (getStarts().size() == 3, "clean byte then exit: not reopened");
        }

        // 4. crash loop: 3 crashes in 2 minutes -> audio stopped; 6 -> gives up
        dir.getChildFile ("guardian-crashes.txt").deleteFile();
        launchFake();
        int n = 4;
        auto all = waitForStarts (n, 10);
        juce::StringArray modes;

        for (int crash = 1; crash <= 6 && (int) all.size() == n; ++crash)
        {
            std::this_thread::sleep_for (std::chrono::milliseconds (500));
            kill (all.getReference (all.size() - 1).pid, SIGSEGV);
            all = waitForStarts (n + 1, crash == 6 ? 8 : 20);

            if ((int) all.size() == n + 1)
                modes.add (all.getReference (all.size() - 1).mode);

            ++n;
        }

        check (modes.joinIntoString (",") == "on,on,stopped,stopped,stopped",
               "crash loop modes (got " + modes.joinIntoString (",") + ")");
        check ((int) getStarts().size() == 9, "6th crash: gives up (" + juce::String ((int) getStarts().size()) + " starts)");
        check (waitLog ("NOT restarting"), "crashes.log says it gave up");

        // clean up: stop the survivors without reopening anything
        for (auto& s : getStarts())
            kill (s.pid, SIGTERM);

        std::printf ("---- crashes.log ----\n%s\n", log().toRawUTF8());
        std::printf ("guardian test: %s (%d failed)\n", failures == 0 ? "OK" : "FAILED", failures);
        dir.deleteRecursively();
        return failures == 0 ? 0 : 1;
    }

private:
    struct Start { int pid = 0; juce::String mode; bool armed = false; };

    void launchFake()
    {
        children.add (new juce::ChildProcess());
        children.getLast()->start (juce::StringArray { exe.getFullPathName(), guardian::fakeAppArgument, dir.getFullPathName() }, 0);
    }

    juce::Array<Start> getStarts()
    {
        juce::Array<std::pair<juce::Time, Start>> v;
        for (auto& f : dir.findChildFiles (juce::File::findFiles, false, "started-*.txt"))
        {
            auto t = f.loadFileAsString().trim().upToFirstOccurrenceOf ("\n", false, false);
            auto parts = juce::StringArray::fromTokens (t, " ", "");
            if (parts.size() >= 3)
                v.add ({ f.getCreationTime(), { parts[0].getIntValue(), parts[1], parts[2].endsWith ("1") } });
        }
        std::sort (v.begin(), v.end(), [] (auto& x, auto& y) { return x.first < y.first || (x.first == y.first && x.second.pid < y.second.pid); });
        juce::Array<Start> out;
        for (auto& p : v) out.add (p.second);
        return out;
    }

    juce::Array<Start> waitForStarts (int count, int seconds)
    {
        for (int i = 0; i < seconds * 10; ++i)
        {
            if (getStarts().size() >= count) break;
            std::this_thread::sleep_for (std::chrono::milliseconds (100));
        }
        return getStarts();
    }

    /** The guardian writes the line after the relaunch (it waits a few seconds for macOS's crash report). */
    bool waitLog (const juce::String& text)
    {
        for (int i = 0; i < 150 && ! log().contains (text); ++i)
            std::this_thread::sleep_for (std::chrono::milliseconds (100));
        return log().contains (text);
    }

    juce::String log() const    { return guardian::crashLogFile (dir).loadFileAsString(); }

    void check (bool ok, const juce::String& what)
    {
        std::printf ("  [%s] %s\n", ok ? "ok" : "FAIL", what.toRawUTF8());
        if (! ok) ++failures;
    }

    juce::File dir, exe;
    juce::OwnedArray<juce::ChildProcess> children;
    int failures = 0;
};

} // namespace stagerack
