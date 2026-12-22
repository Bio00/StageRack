#pragma once

#include "Engine/SpawnedProcess.h"

/** Part of --selftest: the fork-free child process used while audio is live. */
inline void runSpawnSelfTest (const std::function<void (bool, const juce::String&)>& check)
{
    using stagerack::SpawnedProcess;

    {
        SpawnedProcess p;
        const bool started = p.start ({ "/bin/sh", "-c", "echo out; echo err >&2; exit 3" }, SpawnedProcess::wantStdOut);
        const auto text = p.readAllProcessOutput();
        check (started && text == "out\n" && p.waitForProcessToFinish (4000) && p.getExitCode() == 3,
               "spawned process: captures stdout only, returns the exit code");
    }
    {
        SpawnedProcess p;
        const bool started = p.start ({ "/bin/sleep", "20" }, 0);
        check (started && p.isRunning() && ! p.waitForProcessToFinish (50), "spawned process: still running is reported");
        p.kill();
        check (! p.isRunning() && p.getExitCode() != 0, "spawned process: kill stops it");
    }
    {
        SpawnedProcess p;
        check (! p.start ({ "/nonexistent/tool" }), "spawned process: a missing tool is a failed start");
    }
}
