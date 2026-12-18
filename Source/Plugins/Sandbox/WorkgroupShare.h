#pragma once

#include <JuceHeader.h>

namespace stagerack::sandbox::wg
{

/*  The CoreAudio IO workgroup of the device, shared with the plugin processes. Without it the
    child's realtime thread is not part of the deadline group the engine's own workers join, and
    macOS does not raise the clock for it as it does for them (the measured difference between
    a lone realtime thread and a workgroup member is large on Apple silicon).

    Host: `Server` registers a Mach service (bootstrap_register) named like the shared memory and
    answers every request with a send right of the current device workgroup (auwg::current).
    Child: `fetch` asks it; `Membership` joins the calling (audio) thread. */

class Server
{
public:
    explicit Server (const juce::String& serviceName);
    ~Server();
    bool isRunning() const noexcept   { return running.load(); }

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    std::atomic<bool> running { false };
};

/** Child: asks the host for the device workgroup (+1 retained os_workgroup_t) or nullptr. */
void* fetch (const juce::String& serviceName);

/** Child, audio thread: joins `workgroup` (from `fetch`) for as long as the object lives. */
class Membership
{
public:
    explicit Membership (void* workgroup);
    ~Membership();
    bool joined() const noexcept   { return ok; }
    int error() const noexcept     { return err; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
    bool ok = false;
    int err = 0;
};

void release (void* workgroup);

} // namespace stagerack::sandbox::wg
