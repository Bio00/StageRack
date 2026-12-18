#include "Guardian.h"

#include <csignal>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include <map>
#include <thread>
#include <chrono>
#include <fstream>
#include <sstream>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace stagerack::guardian
{

//==============================================================================
// Settings
//==============================================================================
void Settings::clamp()
{
    delaySeconds  = juce::jlimit (1, 120, delaySeconds);
    maxCrashes    = juce::jlimit (2, 20, maxCrashes);
    windowMinutes = juce::jlimit (1, 120, windowMinutes);
}

Settings Settings::load (juce::PropertiesFile& p)
{
    Settings s;
    s.enabled       = p.getBoolValue ("guardian_enabled", s.enabled);
    s.delaySeconds  = p.getIntValue  ("guardian_delay", s.delaySeconds);
    s.engineOn      = p.getBoolValue ("guardian_engineOn", s.engineOn);
    s.maxCrashes    = p.getIntValue  ("guardian_maxCrashes", s.maxCrashes);
    s.windowMinutes = p.getIntValue  ("guardian_windowMinutes", s.windowMinutes);
    s.notify        = p.getBoolValue ("guardian_notify", s.notify);
    s.writeLog      = p.getBoolValue ("guardian_log", s.writeLog);
    s.clamp();
    return s;
}

void Settings::save (juce::PropertiesFile& p) const
{
    p.setValue ("guardian_enabled", enabled);
    p.setValue ("guardian_delay", delaySeconds);
    p.setValue ("guardian_engineOn", engineOn);
    p.setValue ("guardian_maxCrashes", maxCrashes);
    p.setValue ("guardian_windowMinutes", windowMinutes);
    p.setValue ("guardian_notify", notify);
    p.setValue ("guardian_log", writeLog);
}

juce::String describe (const Settings& s)
{
    if (! s.enabled)
        return "Off: if StageRack crashes it stays closed.";

    return "If StageRack crashes it reopens after " + juce::String (s.delaySeconds) + " s with the last session"
           + (s.engineOn ? " and the audio running" : " and the audio stopped")
           + ". After " + juce::String (s.maxCrashes) + " crashes within " + juce::String (s.windowMinutes)
           + (s.windowMinutes == 1 ? " minute" : " minutes") + " it reopens with the audio stopped, and after "
           + juce::String (s.maxCrashes * 2) + " it gives up. A normal quit never reopens it.";
}

//==============================================================================
// How this run was started
//==============================================================================
static Restart& thisRun()
{
    static Restart r = Restart::none;
    return r;
}

Restart restartKind (const juce::StringArray& cl)
{
    const juce::String key = juce::String (restartedArgument) + "=";

    for (auto& a : cl)
        if (a.startsWith (key))
            return a.fromFirstOccurrenceOf ("=", false, false) == "stopped" ? Restart::engineStopped : Restart::engineOn;

    return Restart::none;
}

Restart restartKind()                          { return thisRun(); }
void init (const juce::StringArray& cl)        { thisRun() = restartKind (cl); }

juce::File crashLogFile (const juce::File& dir) { return dir.getChildFile ("crashes.log"); }

//==============================================================================
// The guardian child: POSIX only, runs before JUCE/AppKit exist
//==============================================================================
namespace
{
    using Args = std::map<std::string, std::string>;

    std::string get (const Args& a, const char* k)
    {
        auto it = a.find (k);
        return it == a.end() ? std::string() : it->second;
    }

    int getInt (const Args& a, const char* k, int def)
    {
        auto v = get (a, k);
        return v.empty() ? def : std::atoi (v.c_str());
    }

    std::string stamp (time_t t)
    {
        char buf[32];
        std::tm tmv {};
        localtime_r (&t, &tmv);
        std::strftime (buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &tmv);
        return buf;
    }

    void appendLog (const std::string& dir, const std::string& line)
    {
        std::ofstream f (dir + "/crashes.log", std::ios::app);
        if (f) f << line << "\n";
    }

    std::vector<time_t> readHistory (const std::string& file)
    {
        std::vector<time_t> v;
        std::ifstream f (file);
        long long t;
        while (f >> t) v.push_back ((time_t) t);
        return v;
    }

    void writeHistory (const std::string& file, const std::vector<time_t>& v)
    {
        std::ofstream f (file, std::ios::trunc);
        for (auto t : v) f << (long long) t << "\n";
    }

    /** Newest macOS crash report of StageRack written since `since`, or empty. */
    std::string findCrashReport (time_t since)
    {
        const char* home = std::getenv ("HOME");
        if (home == nullptr) return {};

        const std::string dir = std::string (home) + "/Library/Logs/DiagnosticReports";
        std::string best;
        time_t bestTime = 0;

        if (DIR* d = opendir (dir.c_str()))
        {
            while (auto* e = readdir (d))
            {
                const std::string n = e->d_name;
                const bool ours = n.rfind ("StageRack", 0) == 0 && (n.size() > 4 && (n.substr (n.size() - 4) == ".ips" || n.substr (n.size() - 6) == ".crash"));
                struct stat st {};

                if (ours && stat ((dir + "/" + n).c_str(), &st) == 0 && st.st_mtime >= since && st.st_mtime >= bestTime)
                {
                    best = n;
                    bestTime = st.st_mtime;
                }
            }
            closedir (d);
        }

        return best;
    }

    bool pidAlive (int pid)
    {
        return pid > 1 && (kill (pid, 0) == 0 || errno == EPERM);
    }

    int spawnAndWait (const std::vector<std::string>& argv, bool wait, const std::vector<std::string>& extraEnv = {})
    {
        std::vector<char*> av;
        for (auto& s : argv) av.push_back (const_cast<char*> (s.c_str()));
        av.push_back (nullptr);

        std::vector<char*> ev;
        for (char** e = environ; e != nullptr && *e != nullptr; ++e) ev.push_back (*e);
        for (auto& s : extraEnv) ev.push_back (const_cast<char*> (s.c_str()));
        ev.push_back (nullptr);

        pid_t pid = 0;
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init (&fa);
        posix_spawn_file_actions_addopen (&fa, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_addopen (&fa, 1, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_addopen (&fa, 2, "/dev/null", O_WRONLY, 0);
        posix_spawnattr_t at;
        posix_spawnattr_init (&at);
        posix_spawnattr_setflags (&at, POSIX_SPAWN_SETSID | POSIX_SPAWN_CLOEXEC_DEFAULT);
        const int err = posix_spawn (&pid, argv[0].c_str(), &fa, &at, av.data(), ev.data());
        posix_spawn_file_actions_destroy (&fa);
        posix_spawnattr_destroy (&at);

        if (err != 0)
            return -err;

        if (! wait)
            return 0;

        int status = 0;
        waitpid (pid, &status, 0);
        return WIFEXITED (status) ? WEXITSTATUS (status) : -1;
    }
}

void runChild (int argc, char** argv)
{
    Args a;
    for (int i = 1; i < argc; ++i)
    {
        const char* eq = std::strchr (argv[i], '=');
        if (eq != nullptr && argv[i][0] != '-')
            a[std::string (argv[i], (size_t) (eq - argv[i]))] = eq + 1;
    }

    signal (SIGHUP, SIG_IGN);
    signal (SIGINT, SIG_IGN);
    signal (SIGPIPE, SIG_IGN);

    const int fd = getInt (a, "fd", -1);
    const int parent = getInt (a, "parent", 0);
    const std::string dir = get (a, "dir");

    if (fd < 0 || parent <= 1 || dir.empty())
        std::_Exit (2);

    // ---- wait for the app to go ------------------------------------------------------------
    bool clean = false;

    for (;;)
    {
        struct pollfd p { fd, POLLIN, 0 };
        const int r = poll (&p, 1, 1000);

        if (r > 0)
        {
            char c = 0;
            const ssize_t n = read (fd, &c, 1);

            if (n == 1)
            {
                if (c == 'D') std::_Exit (0);   // disarmed (settings changed): a new guardian takes over
                if (c == 'C') clean = true;     // the user is quitting
                continue;
            }

            if (n < 0 && errno == EINTR) continue;
            break;                              // EOF: the app is gone
        }

        if (r == 0 && ! pidAlive (parent))      // pipe kept open by something else, app gone
            break;

        if (r < 0 && errno != EINTR)
            break;
    }

    if (clean)
        std::_Exit (0);

    // ---- it crashed ------------------------------------------------------------------------
    const time_t now = std::time (nullptr);
    const int delay = juce::jlimit (1, 120, getInt (a, "delay", 3));
    const int maxCrashes = juce::jlimit (2, 20, getInt (a, "max", 3));
    const int windowSec = juce::jlimit (1, 120, getInt (a, "window", 2)) * 60;
    const bool engineOn = getInt (a, "engine", 1) != 0;
    const bool writeLog = getInt (a, "log", 1) != 0;
    const bool notify = getInt (a, "notify", 1) != 0;

    const std::string histFile = dir + "/guardian-crashes.txt";
    auto hist = readHistory (histFile);
    std::vector<time_t> recent;
    for (auto t : hist)
        if (now - t <= windowSec && t <= now)
            recent.push_back (t);
    recent.push_back (now);
    writeHistory (histFile, recent);

    const int count = (int) recent.size();
    const bool giveUp = count >= maxCrashes * 2;
    const bool stopped = ! engineOn || count >= maxCrashes;

    std::this_thread::sleep_for (std::chrono::seconds (delay));   // also lets the crash report get written

    std::string report;
    std::string line = stamp (now) + "  StageRack (pid " + std::to_string (parent) + ") ended without a normal quit; crash "
                       + std::to_string (count) + " of " + std::to_string (maxCrashes) + " in " + std::to_string (windowSec / 60) + " min";

    // another StageRack already running (the user reopened it by hand during the delay)?
    int other = 0;
    {
        std::ifstream f (dir + "/guardian-app.pid");
        f >> other;
    }

    if (giveUp)
    {
        line += "; too many crashes: NOT restarting";
    }
    else if (other != parent && pidAlive (other))
    {
        line += "; another StageRack is running (pid " + std::to_string (other) + "): not restarting";
    }
    else
    {
        const std::string mode = stopped ? "stopped" : "on";
        const std::string flag = std::string (restartedArgument) + "=" + mode;
        const std::string relaunch = get (a, "relaunch");   // tests: a fake app instead of the real one
        const std::string bundle = get (a, "bundle");
        const std::string exe = get (a, "exe");
        const std::string dataEnv = get (a, "datadirenv");   // STAGERACK_DATA_DIR of the app that crashed
        int rc;

        if (! relaunch.empty())
            rc = spawnAndWait ({ relaunch, fakeAppArgument, dir, flag }, false, { "STAGERACK_DATA_DIR=" + dir });
        else if (! bundle.empty())
        {
            std::vector<std::string> cmd { "/usr/bin/open", "-n" };
            if (! dataEnv.empty()) { cmd.push_back ("--env"); cmd.push_back ("STAGERACK_DATA_DIR=" + dataEnv); }
            cmd.push_back (bundle);
            cmd.push_back ("--args");
            cmd.push_back (flag);
            rc = spawnAndWait (cmd, true);
        }
        else
            rc = spawnAndWait ({ exe, flag }, false, dataEnv.empty() ? std::vector<std::string>() : std::vector<std::string> { "STAGERACK_DATA_DIR=" + dataEnv });

        line += rc == 0 ? "; restarted with the audio " + std::string (stopped ? "STOPPED" : "running")
                        : "; RESTART FAILED (" + std::to_string (rc) + ")";

        if (notify && rc == 0 && relaunch.empty())
        {
            const std::string text = stopped && count >= maxCrashes
                                       ? "StageRack crashed " + std::to_string (count) + " times in a row: reopened with the audio STOPPED."
                                       : "StageRack crashed and was reopened with the last session.";
            spawnAndWait ({ "/usr/bin/osascript", "-e", "display notification \"" + text + "\" with title \"StageRack\"" }, false);
        }
    }

    // the macOS crash report is written a few seconds after the crash: look for it once the app is on its way back
    if (writeLog)
    {
        for (int i = 0; i < 5 && report.empty(); ++i)
        {
            report = findCrashReport (now - 30);
            if (report.empty()) std::this_thread::sleep_for (std::chrono::seconds (1));
        }

        appendLog (dir, line + (report.empty() ? std::string() : "; macOS report " + report));
    }

    std::_Exit (0);
}

//==============================================================================
// App side
//==============================================================================
namespace { volatile int signalFd = -1; }

static void stopSignalHandler (int sig)
{
    const int fd = signalFd;
    if (fd >= 0) { const char c = 'C'; (void) ! write (fd, &c, 1); }   // a deliberate stop, not a crash
    signal (sig, SIG_DFL);
    raise (sig);
}

Link& Link::get()
{
    static Link l;
    return l;
}

void Link::disarm()
{
    if (writeFd >= 0)
    {
        const char c = 'D';
        (void) ! write (writeFd, &c, 1);
        signalFd = -1;
        close (writeFd);
        writeFd = -1;
    }
}

void Link::markCleanQuit() noexcept
{
    if (writeFd >= 0)
    {
        const char c = 'C';
        (void) ! write (writeFd, &c, 1);
    }
}

void Link::configure (const Settings& s, const juce::File& dataDir)
{
    disarm();

    if (! allowed || ! s.enabled || std::getenv ("STAGERACK_NO_GUARDIAN") != nullptr)
        return;

    // who is "the" StageRack: the guardian does not relaunch over a copy the user opened by hand
    dataDir.getChildFile ("guardian-app.pid").replaceWithText (juce::String ((int) getpid()));

    int fds[2];
    if (pipe (fds) != 0)
        return;

    fcntl (fds[0], F_SETFD, FD_CLOEXEC);
    fcntl (fds[1], F_SETFD, FD_CLOEXEC);   // scanner / probe children must not keep the pipe open

    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    juce::File bundle = exe.getParentDirectory().getParentDirectory().getParentDirectory();   // X.app/Contents/MacOS/X
    if (! bundle.hasFileExtension ("app") || testRelaunchExecutable != juce::File())
        bundle = juce::File();

    const char* envDir = std::getenv ("STAGERACK_DATA_DIR");

    std::vector<std::string> args {
        exe.getFullPathName().toStdString(), childArgument,
        "fd=" + std::to_string (fds[0]),
        "parent=" + std::to_string ((int) getpid()),
        "delay=" + std::to_string (s.delaySeconds),
        "engine=" + std::to_string (s.engineOn ? 1 : 0),
        "max=" + std::to_string (s.maxCrashes),
        "window=" + std::to_string (s.windowMinutes),
        "notify=" + std::to_string (s.notify ? 1 : 0),
        "log=" + std::to_string (s.writeLog ? 1 : 0),
        "dir=" + dataDir.getFullPathName().toStdString(),
        "exe=" + exe.getFullPathName().toStdString(),
        "bundle=" + bundle.getFullPathName().toStdString()
    };

    if (envDir != nullptr)
        args.push_back (std::string ("datadirenv=") + envDir);

    if (testRelaunchExecutable != juce::File())
        args.push_back ("relaunch=" + testRelaunchExecutable.getFullPathName().toStdString());

    std::vector<char*> av;
    for (auto& a : args) av.push_back (const_cast<char*> (a.c_str()));
    av.push_back (nullptr);

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init (&fa);
    posix_spawn_file_actions_addopen (&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen (&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen (&fa, 2, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addinherit_np (&fa, fds[0]);
    posix_spawnattr_t at;
    posix_spawnattr_init (&at);
    posix_spawnattr_setflags (&at, POSIX_SPAWN_SETSID | POSIX_SPAWN_CLOEXEC_DEFAULT);   // own session: Ctrl-C / Xcode stop do not reach it
    pid_t pid = 0;
    const int err = posix_spawn (&pid, args[0].c_str(), &fa, &at, av.data(), environ);
    posix_spawn_file_actions_destroy (&fa);
    posix_spawnattr_destroy (&at);
    close (fds[0]);

    if (err != 0)
    {
        close (fds[1]);
        return;
    }

    writeFd = fds[1];
    guardianPid = (int) pid;
    signalFd = writeFd;

    static bool handlers = false;
    if (! handlers)
    {
        handlers = true;
        for (int sig : { SIGTERM, SIGINT, SIGHUP })
            signal (sig, stopSignalHandler);
    }
}

} // namespace stagerack::guardian
