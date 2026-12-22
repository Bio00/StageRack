#pragma once

#include <juce_core/juce_core.h>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <crt_externs.h>

namespace stagerack
{

/**
    A child process started with posix_spawn, with the parts of juce::ChildProcess the app uses.

    Use this for anything that can run while audio is live: juce::ChildProcess uses fork(), which
    duplicates the whole memory map of the app (plugins included) and stalls the audio thread for
    milliseconds; posix_spawn creates the child without touching the parent's memory.
*/
class SpawnedProcess
{
public:
    enum StreamFlags { wantStdOut = 1, wantStdErr = 2 };

    SpawnedProcess() = default;

    ~SpawnedProcess()
    {
        closePipe();
        isRunning();   // reaps a child that has already finished
    }

    bool start (const juce::StringArray& arguments, int streamFlags = wantStdOut | wantStdErr)
    {
        jassert (pid <= 0);   // one child per object

        if (arguments.isEmpty())
            return false;

        int fds[2];

        if (pipe (fds) != 0)
            return false;

        fcntl (fds[0], F_SETFD, FD_CLOEXEC);
        fcntl (fds[1], F_SETFD, FD_CLOEXEC);

        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init (&actions);
        posix_spawn_file_actions_addopen (&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);

        for (auto [fd, flag] : { std::pair<int, int> { STDOUT_FILENO, wantStdOut },
                                 std::pair<int, int> { STDERR_FILENO, wantStdErr } })
        {
            if ((streamFlags & flag) != 0)
                posix_spawn_file_actions_adddup2 (&actions, fds[1], fd);
            else
                posix_spawn_file_actions_addopen (&actions, fd, "/dev/null", O_WRONLY, 0);
        }

        posix_spawnattr_t attributes;
        posix_spawnattr_init (&attributes);
        posix_spawnattr_setflags (&attributes, POSIX_SPAWN_CLOEXEC_DEFAULT);   // no other descriptor leaks into the child

        std::vector<char*> argv;

        for (auto& a : arguments)
            argv.push_back (const_cast<char*> (a.toRawUTF8()));

        argv.push_back (nullptr);

        pid_t child = 0;
        const int error = posix_spawnp (&child, argv[0], &actions, &attributes, argv.data(), *_NSGetEnviron());

        posix_spawnattr_destroy (&attributes);
        posix_spawn_file_actions_destroy (&actions);
        close (fds[1]);

        if (error != 0)
        {
            close (fds[0]);
            return false;
        }

        pid = child;
        readFd = fds[0];
        return true;
    }

    bool isRunning()
    {
        if (pid <= 0 || finished)
            return false;

        int s = 0;
        const auto r = waitpid (pid, &s, WNOHANG);

        if (r == 0 || (r < 0 && errno == EINTR))
            return true;

        finished = true;
        status = r == pid ? s : -1;
        return false;
    }

    /** Blocks until the child closes its output. */
    juce::String readAllProcessOutput()
    {
        juce::MemoryOutputStream out;

        while (readFd >= 0)
        {
            char buffer[2048];
            const auto n = read (readFd, buffer, sizeof (buffer));

            if (n > 0)
                out.write (buffer, (size_t) n);
            else if (n == 0 || errno != EINTR)
                break;
        }

        return out.toString();
    }

    bool waitForProcessToFinish (int timeoutMs)
    {
        const auto end = juce::Time::getMillisecondCounter() + (juce::uint32) juce::jmax (0, timeoutMs);

        do
        {
            if (! isRunning())
                return true;

            juce::Thread::sleep (2);
        }
        while (juce::Time::getMillisecondCounter() < end);

        return false;
    }

    bool kill()
    {
        if (! isRunning())
            return true;

        const bool sent = ::kill (pid, SIGKILL) == 0;
        waitForProcessToFinish (1000);
        return sent;
    }

    /** The exit code of a finished child; non-zero if it crashed or is still running. */
    juce::uint32 getExitCode()
    {
        if (isRunning() || pid <= 0 || status < 0 || ! WIFEXITED (status))
            return 1;

        return (juce::uint32) WEXITSTATUS (status);
    }

private:
    void closePipe()
    {
        if (readFd >= 0)
            close (readFd);

        readFd = -1;
    }

    pid_t pid = 0;
    int readFd = -1, status = -1;
    bool finished = false;

    JUCE_DECLARE_NON_COPYABLE (SpawnedProcess)
};

} // namespace stagerack
