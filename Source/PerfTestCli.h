#pragma once

#include "Engine/PerfTest.h"
#include "Plugins/PluginManager.h"
#include <CoreFoundation/CoreFoundation.h>

namespace stagerack
{

/** Developer check of the in-app tests without the window (reached from --selftest when
    STAGERACK_PERFTEST_CLI is set, so Main.cpp stays as it is):

        STAGERACK_PERFTEST_CLI=session|synthetic|latency
        STAGERACK_PERFTEST_ARGS="device=<name> buffer=64 racks=4 seconds=10 plugin=Feedback format=AudioUnit out=1 in=1 signal=0 rack=1"

    session: opens the device, puts `racks` racks with the plugin in the engine, runs the test on them.
    synthetic: the child-process mode (needs plugin and format). latency: loopback out -> in and, with rack=1, through one rack. */
/** Lets the message loop work for a while (the modal loops are off in this build): the runners' timers need it. */
inline void spinLoop (int ms) { CFRunLoopRunInMode (kCFRunLoopDefaultMode, ms / 1000.0, false); }

inline int runPerfTestCli (const juce::String& mode, const juce::String& argString)
{
    juce::StringPairArray kv;
    for (auto& t : juce::StringArray::fromTokens (argString, " ", "\""))
        if (t.contains ("="))
            kv.set (t.upToFirstOccurrenceOf ("=", false, false), t.fromFirstOccurrenceOf ("=", false, false).unquoted());

    auto geti = [&] (const char* k, int d) { return kv.containsKey (k) ? kv[k].getIntValue() : d; };
    const auto deviceName = kv.getValue ("device", "");
    const int buffer = geti ("buffer", 64), racks = geti ("racks", 2), seconds = geti ("seconds", 10);

    auto* pm = new PluginManager();    // leaked on purpose: its destructor saves files
    auto* engine = new AudioEngine();

    auto findPlugin = [&] () -> std::optional<juce::PluginDescription>
    {
        for (auto& d : pm->getKnownList().getTypes())   // an exact name first ("De-Feedback", not "De-FeedbackBIO")
            if (d.name.equalsIgnoreCase (kv.getValue ("plugin", "feedback")) && (! kv.containsKey ("format") || d.pluginFormatName == kv["format"]))
                return d;

        for (auto& d : pm->getKnownList().getTypes())
            if (d.name.containsIgnoreCase (kv.getValue ("plugin", "feedback")) && (! kv.containsKey ("format") || d.pluginFormatName == kv["format"]))
                return d;
        return std::nullopt;
    };

    auto openDevice = [&]
    {
        auto& dm = engine->getDeviceManager();
        dm.initialise (32, 32, nullptr, false);
        auto setup = dm.getAudioDeviceSetup();
        if (deviceName.isNotEmpty())
            setup.inputDeviceName = setup.outputDeviceName = deviceName;
        setup.sampleRate = 48000.0;
        setup.bufferSize = buffer;
        setup.useDefaultInputChannels = setup.useDefaultOutputChannels = false;
        setup.inputChannels.setRange (0, 32, true);
        setup.outputChannels.setRange (0, 32, true);
        const auto err = dm.setAudioDeviceSetup (setup, true);
        if (dm.getCurrentAudioDevice() == nullptr) { std::cout << "device error: " << err << std::endl; return false; }
        std::cout << "device " << dm.getCurrentAudioDevice()->getName() << " " << dm.getCurrentAudioDevice()->getCurrentBufferSizeSamples() << " smp" << std::endl;
        return true;
    };

    auto addRacks = [&] (int n)
    {
        const auto desc = findPlugin();
        if (! desc.has_value()) { std::cout << "plugin not found in the known list" << std::endl; return false; }

        for (int r = 0; r < n; ++r)
        {
            auto& rack = engine->addRack();
            rack.inputChannel = r;
            rack.stereoInput = false;
            rack.outputChannel = 0;
            juce::String err;
            auto p = pm->getFormatManager().createPluginInstance (*desc, 48000.0, buffer, err);
            if (p != nullptr)
                std::cout << "  plugin " << p->getName() << " " << p->getTotalNumInputChannels() << "->" << p->getTotalNumOutputChannels() << " latency " << p->getLatencySamples() << std::endl;
            if (p == nullptr) { std::cout << "create failed: " << err << std::endl; return false; }
            Rack::configurePlugin (*p, 48000.0, buffer);
            rack.setPlugin (0, std::move (p));
        }
        return true;
    };

    bool finished = false;

    if (mode == "synthetic")
    {
        const auto desc = findPlugin();
        if (! desc.has_value()) { std::cout << "plugin not found" << std::endl; return 1; }
        perf::PerfOptions o;
        o.source = perf::PerfOptions::synthetic;
        o.ignoreBusy = geti ("ignorebusy", 0) != 0;
        o.seconds = seconds; o.racks = racks; o.buffer = buffer; o.deviceHint = deviceName;
        o.format = desc->pluginFormatName; o.pluginId = desc->fileOrIdentifier; o.pluginName = desc->name;
        o.perRack = geti ("perrack", 1);
        auto* runner = new perf::PerfTestRunner (*engine);
        runner->onFinished = [&] (const perf::Result& r, bool) { std::cout << perf::toText (r) << std::endl; finished = true; };
        juce::String err;
        if (! engine->getDeviceManager().getCurrentAudioDevice() && ! openDevice()) return 1;   // the swap needs the app's device open
        engine->getDeviceManager().addAudioCallback (engine);
        if (! runner->start (o, err)) { std::cout << err << std::endl; return 1; }
        while (! finished)
            spinLoop (100);
        return 0;
    }

    if (! openDevice())
        return 1;

    if (mode == "session")
    {
        if (! addRacks (racks)) return 1;   // before the engine starts: its aboutToStart prepares them
        if (geti ("engineon", 1) != 0)
            engine->getDeviceManager().addAudioCallback (engine);
        perf::PerfOptions o;
        o.seconds = seconds;
        o.ignoreBusy = geti ("ignorebusy", 0) != 0;
        o.realInputs = geti ("real", 0) != 0;
        o.warmupSec = 2.0;
        auto* runner = new perf::PerfTestRunner (*engine);
        runner->onFinished = [&] (const perf::Result& r, bool) { std::cout << perf::toText (r) << std::endl; finished = true; };
        juce::String err;
        const auto c0 = engine->getCallbackCount();
        if (! runner->start (o, err)) { std::cout << err << std::endl; return 1; }
        while (! finished)
            spinLoop (100);
        spinLoop (1500);
        std::cout << "engine callbacks before the test " << c0 << ", after it and 1.5 s back on the device: " << engine->getCallbackCount()
                  << " (the engine counts again from 0 on restart; > 0 means it runs)" << std::endl;
        return 0;
    }

    if (mode == "latency")
    {
        const bool withRack = geti ("rack", 0) != 0;
        if (withRack && ! addRacks (1)) return 1;
        engine->getDeviceManager().addAudioCallback (engine);
        perf::LatencyOptions o;
        o.signal = (perf::Signal) geti ("signal", 0);
        o.reps = geti ("reps", 8);
        o.loopOut = geti ("out", 1) - 1;
        o.loopIn = geti ("in", 1) - 1;
        o.doLoop = geti ("loop", 1) != 0;
        o.ignoreBusy = geti ("ignorebusy", 0) != 0;
        o.doRack = withRack;
        o.rackId = withRack ? engine->getRack (0).getId() : -1;
        o.levelDb = (double) geti ("level", -20);
        auto* runner = new perf::LatencyRunner (*engine);
        runner->onFinished = [&] (const perf::LatencyResult& r, bool) { std::cout << perf::toText (r) << std::endl; finished = true; };
        juce::String err;
        if (! runner->start (o, err)) { std::cout << err << std::endl; return 1; }
        while (! finished)
            spinLoop (100);
        return 0;
    }

    std::cout << "unknown mode" << std::endl;
    return 1;
}

} // namespace stagerack
