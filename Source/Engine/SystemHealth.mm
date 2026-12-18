#import <Foundation/Foundation.h>
#import <AVFoundation/AVFoundation.h>
#include <dispatch/dispatch.h>
#include <libproc.h>
#include <sys/sysctl.h>
#include <string>
#include <cstring>
#include <unistd.h>
#include <vector>
#include <atomic>
#include "SystemHealth.h"

namespace stagerack::systemhealth
{

void beginLiveActivity()
{
    static id<NSObject> activity = nil;

    if (activity != nil)
        return;

    // UserInitiated includes IdleSystemSleepDisabled; LatencyCritical keeps timers precise
    activity = [[NSProcessInfo processInfo] beginActivityWithOptions: NSActivityUserInitiated | NSActivityLatencyCritical
                                                              reason: @"Live audio processing"];
   #if ! __has_feature(objc_arc)
    [activity retain];
   #endif
}

bool isLowPowerMode()
{
    auto* info = [NSProcessInfo processInfo];

    if ([info respondsToSelector: @selector (isLowPowerModeEnabled)])
        return [info isLowPowerModeEnabled];

    return false;
}

int thermalState()
{
    return (int) [[NSProcessInfo processInfo] thermalState];
}

static std::atomic<int> pressure { 0 };

int memoryPressure()
{
    static dispatch_source_t source = nullptr;

    if (source == nullptr)
    {
        source = dispatch_source_create (DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
                                         DISPATCH_MEMORYPRESSURE_NORMAL | DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL,
                                         dispatch_get_main_queue());
        if (source != nullptr)
        {
            dispatch_source_set_event_handler (source, ^{
                const auto flags = dispatch_source_get_data (source);
                pressure = (flags & DISPATCH_MEMORYPRESSURE_CRITICAL) ? 2 : ((flags & DISPATCH_MEMORYPRESSURE_WARN) ? 1 : 0);
            });
            dispatch_resume (source);
        }
    }

    return pressure.load();
}

static std::atomic<int> micStatus { -1 };
static std::atomic<double> micCheckedAt { -1.0e9 };

int micAccess()
{
    // the answer changes only when the user flips it in System Settings: ask at most every 30 s
    // (every call is an IPC round trip to tccd)
    const auto now = juce::Time::getMillisecondCounterHiRes();

    if (micStatus.load() < 0 || now - micCheckedAt.load() > 30000.0)
    {
        micStatus = (int) [AVCaptureDevice authorizationStatusForMediaType: AVMediaTypeAudio];
        micCheckedAt = now;
    }

    return micStatus.load();
}

void requestMicAccess()
{
    if (micAccess() != (int) AVAuthorizationStatusNotDetermined)
        return;

    [AVCaptureDevice requestAccessForMediaType: AVMediaTypeAudio completionHandler: ^(BOOL) { micStatus = -1; }];
}

static bool isStageRackExe (int pid)
{
    char path[PROC_PIDPATHINFO_MAXSIZE] {};
    if (proc_pidpath (pid, path, sizeof (path)) <= 0)
        return false;
    const char* slash = std::strrchr (path, '/');
    return std::strcmp (slash != nullptr ? slash + 1 : path, "StageRack") == 0;
}

/** argv[1] of a process ("" if none / unreadable). Helpers and tools of StageRack always have a "--flag" there; the app does not. */
static std::string secondArg (int pid)
{
    int mib[3] = { CTL_KERN, KERN_PROCARGS2, pid };
    size_t size = 0;
    if (sysctl (mib, 3, nullptr, &size, nullptr, 0) != 0 || size < 8)
        return {};

    std::vector<char> buf (size);
    if (sysctl (mib, 3, buf.data(), &size, nullptr, 0) != 0 || size < 8)
        return {};

    int argc = 0;
    std::memcpy (&argc, buf.data(), sizeof (int));
    size_t i = sizeof (int);
    while (i < size && buf[i] != 0) ++i;        // executable path
    while (i < size && buf[i] == 0) ++i;        // padding
    for (int a = 0; a < 2 && i < size; ++a)     // argv[0], argv[1]
    {
        const size_t start = i;
        while (i < size && buf[i] != 0) ++i;
        if (a == 1 && argc > 1)
            return std::string (buf.data() + start, i - start);
        ++i;
    }
    return {};
}

int otherStageRackCount()
{
    static std::atomic<int> cached { 0 };
    static std::atomic<double> checkedAt { -1.0e9 };
    const auto now = juce::Time::getMillisecondCounterHiRes();

    if (now - checkedAt.load() < 10000.0)
        return cached.load();

    checkedAt = now;
    const int self = (int) ::getpid();
    const int bytes = proc_listpids (PROC_ALL_PIDS, 0, nullptr, 0);
    std::vector<int> pids ((size_t) juce::jmax (0, bytes) / sizeof (int) + 64);
    const int got = proc_listpids (PROC_ALL_PIDS, 0, pids.data(), (int) (pids.size() * sizeof (int)));
    int n = 0;

    for (int i = 0; i < got / (int) sizeof (int); ++i)
    {
        const int pid = pids[(size_t) i];
        if (pid <= 1 || pid == self || ! isStageRackExe (pid))
            continue;

        proc_bsdinfo info {};
        if (proc_pidinfo (pid, PROC_PIDTBSDINFO, 0, &info, sizeof (info)) != (int) sizeof (info))
            continue;

        const int parent = (int) info.pbi_ppid;
        if (parent == self || (parent > 1 && isStageRackExe (parent)))
            continue;   // a helper of ours or of the other StageRack (scanner, sandbox, probe)

        if (const auto arg = secondArg (pid); arg.rfind ("--", 0) == 0 && arg.rfind ("--srk-restarted", 0) != 0)
            continue;   // a tool or helper (guardian, bench, scanner...) that outlived its parent: not a second app

        ++n;
    }

    cached = n;
    return n;
}

juce::String problems()
{
    juce::StringArray p;

    if (otherStageRackCount() > 0)  p.add ("2ND STAGERACK");

    if (const auto mic = micAccess(); mic == (int) AVAuthorizationStatusDenied || mic == (int) AVAuthorizationStatusRestricted)
        p.add ("NO MIC ACCESS");

    if (isLowPowerMode())       p.add ("LOW POWER MODE");
    if (thermalState() >= 2)    p.add (thermalState() >= 3 ? "OVERHEATING" : "HOT");
    if (memoryPressure() >= 1)  p.add (memoryPressure() >= 2 ? "OUT OF MEMORY" : "LOW MEMORY");

    return p.joinIntoString (" \xc2\xb7 ");
}

} // namespace stagerack::systemhealth
