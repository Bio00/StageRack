#pragma once
#include <JuceHeader.h>
#include <mach/mach_time.h>

namespace stagerack::auwg
{
/** Audio Units can ask for the audio workgroup of the thread that renders them
    (kAudioUnitProperty_RenderContextObserver): with it a plugin can make its own
    worker threads join the device's workgroup, so macOS schedules them for the
    deadline. JUCE's AU host never tells them; we do. */

/** The IO workgroup of the CoreAudio device with this name (+1 retained), or nullptr. */
void* copyDeviceWorkgroup (const juce::String& deviceName);
void releaseWorkgroup (void* wg);

/** One instance's observer, tagged with the instance it belongs to. Move-only. */
struct Context
{
    Context() = default;
    explicit Context (juce::AudioPluginInstance* p);   // message thread: reads the AU property
    Context (Context&& o) noexcept { swap (o); }
    Context& operator= (Context&& o) noexcept { Context t (std::move (o)); swap (t); return *this; }
    ~Context();
    void swap (Context& o) noexcept { std::swap (inst, o.inst); std::swap (observer, o.observer); std::swap (told, o.told); }

    /** Audio thread, before rendering `p`: tells the plugin when the workgroup changed. */
    void notify (const juce::AudioPluginInstance& p, void* workgroup) noexcept;

    /** Audio thread, before rendering `p`: true when the plugin may be about to get a render-context callback: we are going
        to tell it a new workgroup, or the device's workgroup changed in the last 3 s (the worker threads leave and rejoin it
        and macOS then notifies the plugin by itself). The handler talks to the plugin's own helper threads, which a hop
        running on another thread (docs/DEV-NOTES.md, "De-Feedback hop thread") must not be using at that moment. */
    bool contextMayChange (const juce::AudioPluginInstance& p, void* workgroup) const noexcept;

    const juce::AudioPluginInstance* inst = nullptr;
    void* observer = nullptr;   // retained AURenderContextObserver block
    void* told = nullptr;
};

/** Current device workgroup (set when the device starts), read by the racks. */
inline std::atomic<void*> current { nullptr };
inline std::atomic<bool> enabled { true };
/** mach_absolute_time() of the last change of `current`; call noteChange() whenever it is replaced. */
inline std::atomic<uint64_t> changedAt { 0 };
inline void noteChange() noexcept { changedAt.store (mach_absolute_time(), std::memory_order_release); }

inline bool Context::contextMayChange (const juce::AudioPluginInstance& p, void* workgroup) const noexcept
{
    if (observer == nullptr || &p != inst)
        return false;
    static const uint64_t window = [] { mach_timebase_info_data_t tb {}; mach_timebase_info (&tb); return 3000000000ull * tb.denom / tb.numer; }();
    const auto at = changedAt.load (std::memory_order_acquire);
    return workgroup != told || (at != 0 && mach_absolute_time() - at < window);
}
}
