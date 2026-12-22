#pragma once

#include "Engine/ShowMode.h"
#include "Engine/SpawnedProcess.h"

/** Part of --selftest: the sudo rule of Show mode (checked with visudo, nothing is installed). */
inline void runShowModeSelfTest (const std::function<void (bool, const juce::String&)>& check)
{
    using stagerack::showmode::Controller;

    const auto rule = Controller::permissionRule ("mario.rossi");
    check (rule.startsWith ("mario.rossi ALL=(root) NOPASSWD: /usr/bin/tmutil disable,") && ! rule.contains ("ALL ALL"),
           "show mode: the sudo rule lists only its four commands");
    check (Controller::permissionRule ("x ALL=(ALL) ALL").isEmpty() && Controller::permissionRule ("a'; rm -rf /").isEmpty()
               && Controller::permissionRule ({}).isEmpty(),
           "show mode: unsafe user names get no rule");

    // on and off again at once: nothing may stay noted as "to give back" (dry run: the system is not touched)
    {
        setenv ("STAGERACK_SHOW_ADMIN_DRY", "1", 1);
        const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("stagerack-showtest");
        dir.createDirectory();
        stagerack::showmode::Options o;
        o.preventSleep = o.keepDisplayOn = o.stopTimeMachine = o.watchSpotlight = false;
        o.useAdmin = true;
        auto& c = Controller::get();
        bool clean = true;

        for (int i = 0; i < 10; ++i)
        {
            c.activate (o, false, dir);
            juce::Thread::sleep (i * 3);
            c.deactivate();
            juce::Thread::sleep (80);
            clean = clean && ! dir.getChildFile ("show-admin.flag").existsAsFile();
        }

        unsetenv ("STAGERACK_SHOW_ADMIN_DRY");
        dir.deleteRecursively();
        check (clean, "show mode: switched off at once, nothing is left to give back");
    }

    juce::TemporaryFile file;
    file.getFile().replaceWithText (rule + "\n", false, false, "\n");
    stagerack::SpawnedProcess p;
    const bool started = p.start ({ "/usr/sbin/visudo", "-cf", file.getFile().getFullPathName() });
    p.readAllProcessOutput();
    check (started && p.waitForProcessToFinish (5000) && p.getExitCode() == 0, "show mode: visudo accepts the rule");
}
