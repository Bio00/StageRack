#pragma once
// --soak <file.stagerack> [device] [--seconds 120] [--block 32] [--input file.wav] [--quiet-ui] [--rt-guard] [--isolate]
//   --dup N [--dup-every ms]: instead of the show actions, duplicate the first rack N times (then delete the copies) while the audio
//   runs, and print what each edit cost (late / skipped / silent callbacks, worst callback, hop thread late hops)
// Long run of a REAL session on a real CoreAudio device, with what happens in a show going on at
// the same time on the message thread: scene recalls, plugin parameters, mutes, graph rebuilds,
// racks added and removed, undo snapshots (unless --quiet-ui). Every rack hears its own input
// (noise, or the file at a different moment per channel). Reports every 10 s and at the end:
// late / skipped / silent callbacks (DropoutMonitor), worst callback, how often the audio thread
// waited for a lock or gave up (rt::lockWaits / lockMisses) and, with --rt-guard, every memory
// allocation made by OUR audio code (rt::installGuard). The session file is never written.
// Exits with _Exit (plugins are not destroyed, plugins.xml not saved).
#include <JuceHeader.h>
#include "Engine/Session.h"
#include "Engine/RtLock.h"
#include "Engine/RtGuard.h"
#include "Plugins/PluginManager.h"
#include "Plugins/Sandbox/SandboxedPlugin.h"

namespace stagerack
{

class SoakTest final : private juce::Timer
{
public:
    explicit SoakTest (const juce::StringArray& a) : args (a) {}

    int start()
    {
        const auto idx = args.indexOf ("--soak");
        file = juce::File (args[idx + 1]);
        deviceHint = args[idx + 2].isNotEmpty() && ! args[idx + 2].startsWith ("--") ? args[idx + 2] : juce::String ("MacBook");
        if (const auto i = args.indexOf ("--seconds"); i >= 0) seconds = args[i + 1].getIntValue();
        if (const auto i = args.indexOf ("--block"); i >= 0) bs = args[i + 1].getIntValue();
        actions = ! args.contains ("--quiet-ui");
        if (const auto i = args.indexOf ("--dup"); i >= 0) { dupLeft = args[i + 1].getIntValue(); dupTotal = dupLeft; actions = false; }
        if (const auto i = args.indexOf ("--wake-probes"); i >= 0) Rack::wakeNeedProbes = juce::jmax (1, args[i + 1].getIntValue());   // 1000000 = the cold-core emulation
        if (const auto i = args.indexOf ("--dup-every"); i >= 0) dupEveryMs = args[i + 1].getDoubleValue();

        if (args.contains ("--rt-guard"))
        {
            rt::installGuard();

            // positive control: an allocation in host scope must be seen, one in plugin scope not
            const auto before = rt::guardHits();
            static void* (*volatile allocate) (size_t) = std::malloc;   // not elided by the optimizer
            static void (*volatile release) (void*) = std::free;
            {
                const rt::HostScope host;
                { const rt::PluginScope plugin; release (allocate (64)); }
                const auto inPlugin = rt::guardHits() - before;
                release (allocate (64));
                const auto inHost = rt::guardHits() - before - inPlugin;
                std::cout << "rt guard self-check: host allocation seen " << inHost << "x, plugin allocation seen "
                          << inPlugin << "x -> " << (inHost >= 1 && inPlugin == 0 ? "OK" : "NOT WORKING") << std::endl;
            }
            rt::resetGuard();
        }

        if (args.contains ("--isolate"))
        {
            features::enabled[features::isolation] = true;
            auto c = sandbox::IsolationPolicy::get();
            c.mode = sandbox::IsolationPolicy::Mode::all;
            sandbox::IsolationPolicy::set (c);
        }
        if (const auto i = args.indexOf ("--sandbox-spin"); i >= 0) sandbox::SandboxedPlugin::defaultSpinMicros = args[i + 1].getDoubleValue();   // EXPERIMENTAL: every plugin in its own process

        auto xml = juce::XmlDocument::parse (file);
        if (xml == nullptr) { std::cout << "cannot read " << file.getFullPathName() << std::endl; return 1; }
        session.loadFromTree (juce::ValueTree::fromXml (*xml), file, false);

        // inputs: one long mono signal, channel c reads it 37 s * c later
        const int len = 48000 * 120;
        signal.setSize (1, len);
        if (const auto i = args.indexOf ("--input"); i >= 0)
        {
            juce::AudioFormatManager afm;
            afm.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader (afm.createReaderFor (juce::File (args[i + 1])));
            if (reader == nullptr) { std::cout << "cannot read " << args[i + 1] << std::endl; return 1; }
            juce::AudioBuffer<float> tmp (2, len);
            reader->read (&tmp, 0, len, 0, true, true);
            signal.copyFrom (0, 0, tmp, 0, 0, len);
        }
        else
        {
            juce::Random rnd (3);
            for (int i = 0; i < len; ++i)
                signal.setSample (0, i, (rnd.nextFloat() * 0.2f - 0.1f) * (0.3f + 0.7f * (float) ((i / 24000) % 2)));
        }

        std::cout << "soak: " << file.getFileName() << ", " << seconds << " s at " << bs << " smp, show actions "
                  << (actions ? "ON" : "off") << ", rt guard " << (rt::guardInstalled() ? "ON" : "off")
                  << ", plugins " << (args.contains ("--isolate") ? "ISOLATED" : "in process") << std::endl;
        startTimer (100);
        return 0;
    }

private:
    const juce::StringArray args;
    juce::File file;
    juce::String deviceHint;
    int seconds = 120, bs = 32, ticks = 0, step = 0;
    bool actions = true, running = false;
    double startMs = 0, lastReportMs = 0;
    juce::Random rnd { 11 };
    juce::AudioBuffer<float> signal;
    std::vector<Rack*> added;
    juce::StringArray done;

    AudioEngine engine;
    PluginManager plugins;
    Session session { engine, plugins };
    juce::AudioDeviceManager dm;

    struct Proxy final : juce::AudioIODeviceCallback
    {
        explicit Proxy (SoakTest& t) : test (t) {}
        SoakTest& test;
        std::vector<const float*> ins;
        int pos = 0, numIns = 0;
        double periodMs = 1;
        std::atomic<juce::uint32> callbacks { 0 }, late { 0 };
        std::atomic<float> worst { 0.0f }, windowWorst { 0.0f };

        void audioDeviceAboutToStart (juce::AudioIODevice* d) override
        {
            periodMs = 1000.0 * d->getCurrentBufferSizeSamples() / d->getCurrentSampleRate();
            test.engine.audioDeviceAboutToStart (d);
            numIns = 64;
            juce::BigInteger on;
            on.setRange (0, numIns, true);
            test.engine.setChannelMaps (on, numIns, d->getActiveOutputChannels(), d->getOutputChannelNames().size());
            ins.assign ((size_t) numIns, nullptr);
        }

        void audioDeviceStopped() override { test.engine.audioDeviceStopped(); }

        void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int no, int n,
                                               const juce::AudioIODeviceCallbackContext& ctx) override
        {
            const auto t0 = juce::Time::getHighResolutionTicks();
            const int len = test.signal.getNumSamples();
            for (int c = 0; c < numIns; ++c)
                ins[(size_t) c] = test.signal.getReadPointer (0, (pos + c * 48000 * 37) % (len - 4096));
            pos = (pos + n) % (len - 4096);

            test.engine.audioDeviceIOCallbackWithContext (ins.data(), numIns, out, no, n, ctx);
            for (int c = 0; c < no; ++c)
                if (out[c] != nullptr)
                    juce::FloatVectorOperations::clear (out[c], n);   // never to the speakers

            const auto ms = (float) (juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) * 1000.0);
            ++callbacks;
            if (ms > periodMs) ++late;
            if (ms > worst.load()) worst = ms;
            if (ms > windowWorst.load()) windowWorst = ms;
        }
    } proxy { *this };

    bool openDevice()
    {
        dm.initialise (0, 2, nullptr, false);
        auto setup = dm.getAudioDeviceSetup();
        for (auto* type : dm.getAvailableDeviceTypes())
            for (auto name : (type->scanForDevices(), type->getDeviceNames (false)))
                if (name.containsIgnoreCase (deviceHint))
                    setup.outputDeviceName = name;
        setup.inputDeviceName = {};
        setup.bufferSize = bs;
        setup.sampleRate = 48000.0;
        dm.setAudioDeviceSetup (setup, true);
        if (dm.getCurrentAudioDevice() == nullptr) return false;
        std::cout << "device '" << dm.getCurrentAudioDevice()->getName() << "' " << dm.getCurrentAudioDevice()->getCurrentBufferSizeSamples()
                  << " smp, " << engine.getNumRacks() << " racks, " << session.getNumScenes() << " scenes" << std::endl;
        dm.addAudioCallback (&proxy);
        return true;
    }

    Rack* randomRack()
    {
        if (engine.getNumRacks() == 0) return nullptr;
        return &engine.getRack (rnd.nextInt (engine.getNumRacks()));
    }

    juce::String lastAction;
    double lastActionMs = 0.0;
    void noteAction (const juce::String& what)
    {
        done.addIfNotAlreadyThere (what);
        lastAction = what;
        lastActionMs = juce::Time::getMillisecondCounterHiRes();
    }

    juce::String lastBypass;
    bool bypassActions = ! juce::JUCEApplication::getCommandLineParameterArray().contains ("--no-bypass");

    void showAction()
    {
        // what a sound engineer does during a show, one thing every 100 ms
        switch (step++ % 8)
        {
            case 0:
                if (session.getNumScenes() > 1 && step % 40 == 1) { session.stepScene (1); noteAction ("scene recall"); }
                break;
            case 1:
            {
                std::vector<juce::AudioProcessorParameter*> params;   // continuous parameters of every plugin
                for (int r = 0; r < engine.getNumRacks(); ++r)
                    for (int sl = 0; sl < Rack::maxSlots; ++sl)
                        if (auto* p = engine.getRack (r).getPlugin (sl))
                            for (auto* prm : p->getParameters())
                                if (prm->isAutomatable() && ! prm->isBoolean() && ! prm->isDiscrete() && ! prm->isMetaParameter())
                                    params.push_back (prm);
                if (! params.empty())
                {
                    auto* prm = params[(size_t) rnd.nextInt ((int) params.size())];
                    prm->setValueNotifyingHost (juce::jlimit (0.0f, 1.0f, prm->getValue() + (rnd.nextFloat() - 0.5f) * 0.02f));
                    noteAction ("plugin parameter");
                }
                break;
            }
            case 2:
                if (auto* r = randomRack()) { r->gainDb = juce::jlimit (-20.0f, 6.0f, r->gainDb.load() + (rnd.nextFloat() - 0.5f)); noteAction ("fader"); }
                break;
            case 3:
                engine.rebuildRouting();
                noteAction ("graph rebuild");
                break;
            case 4:
                if (step % 48 == 5)
                {
                    if (added.size() < 2) { added.push_back (&session.addRack()); noteAction ("add rack"); }
                    else { session.removeRack (*added.front()); added.erase (added.begin()); noteAction ("remove rack"); }
                }
                break;
            case 5:
                session.markDirty();   // undo snapshot, as every edit makes
                noteAction ("undo snapshot");
                break;
            case 6:
                if (step % 24 == 7)
                    if (auto* r = randomRack()) { r->muted = ! r->muted.load(); noteAction ("mute"); }
                break;
            case 7:
                if (step % 16 == 8 && bypassActions)   // plugin on / off (true bypass): every 1.6 s
                {
                    std::vector<Rack::Slot*> used;
                    for (int r = 0; r < engine.getNumRacks(); ++r)
                        for (int sl = 0; sl < Rack::maxSlots; ++sl)
                            if (engine.getRack (r).getPlugin (sl) != nullptr)
                                used.push_back (&engine.getRack (r).getSlot (sl));
                    if (! used.empty())
                    {
                        auto& chosen = *used[(size_t) rnd.nextInt ((int) used.size())];
                        auto& b = chosen.bypassed;
                        b = ! b.load();
                        lastBypass = juce::String (b.load() ? "off" : "on") + " at " + juce::String (juce::Time::getMillisecondCounterHiRes() - startMs, 0) + " ms";
                        if (juce::JUCEApplication::getCommandLineParameterArray().contains ("--log-bypass"))
                            std::cout << "BYP " << chosen.plugin->getName() << " (" << chosen.plugin->getPluginDescription().pluginFormatName << ", hop " << chosen.hopCalls.load() << " phase " << chosen.hopPhase.load() << ", owed " << chosen.owed << ", latency " << chosen.plugin->getLatencySamples() << ") " << lastBypass << " late " << engine.dropouts.getLate() << " worst " << proxy.worst.load() << std::endl;
                        noteAction ("plugin bypass");
                    }
                }
                else if (step % 48 == 0)
                {
                    session.toTree();     // what a save does: flushes the stopped plugins
                    noteAction ("session state");
                }
                engine.updateLatencyCompensation();
                session.watchHops();
                break;
        }
    }

    void report (bool final)
    {
        auto& d = engine.dropouts;
        const auto now = juce::Time::getMillisecondCounterHiRes();
        std::cout << "  t=" << juce::String (juce::roundToInt ((now - startMs) / 1000.0)).paddedLeft (' ', 4) << " s  callbacks " << proxy.callbacks.load()
                  << "  late " << d.getLate() << "  skipped " << d.getSkipped() << "  silent " << d.getSilent()
                  << "  worst(10 s) " << juce::String (proxy.windowWorst.load(), 3) << " ms"
                  << "  lock waits " << rt::lockWaits.load() << " misses " << rt::lockMisses.load();
        if (rt::guardInstalled()) std::cout << "  host allocations " << rt::guardHits();
        std::cout << std::endl;
        proxy.windowWorst = 0.0f;

        if (final)
        {
            std::cout << "SOAK " << (d.getTotal() == 0 && rt::lockMisses.load() == 0 ? "CLEAN" : "WITH DROPOUTS")
                      << ": " << proxy.callbacks.load() << " callbacks, worst " << juce::String (proxy.worst.load(), 3)
                      << " ms (budget " << juce::String (proxy.periodMs, 3) << "), late " << d.getLate() << ", skipped "
                      << d.getSkipped() << ", silent " << d.getSilent() << std::endl;
            std::cout << "  actions done: " << done.joinIntoString (", ") << std::endl;

            juce::uint32 dry = 0, late = 0; int isolated = 0;
            for (int r = 0; r < engine.getNumRacks(); ++r)
                for (int sl = 0; sl < Rack::maxSlots; ++sl)
                    if (auto* p = dynamic_cast<sandbox::SandboxedPlugin*> (engine.getRack (r).getPlugin (sl)))
                    {
                        ++isolated;
                        dry += p->getDryBlocks();
                        late += p->getLateBlocks();
                    }
            if (isolated > 0)
                std::cout << "  isolated plugins: " << isolated << ", blocks passed dry " << (int) dry << " (late " << (int) late << ")" << std::endl;
            if (rt::guardInstalled())
                std::cout << "  allocations in host audio code: " << rt::guardHits() << "\n" << rt::guardReport() << std::endl;
        }
    }

    void timerCallback() override
    {
        ++ticks;
        if (! running)
        {
            if (session.getPendingLoads() > 0 && ticks < 600)
                return;
            if (! openDevice()) { std::cout << "no device" << std::endl; std::_Exit (1); }
            running = true;
            startMs = lastReportMs = juce::Time::getMillisecondCounterHiRes();
            return;
        }

        const auto now = juce::Time::getMillisecondCounterHiRes();

        // first 5 s: loading / aligning settle; counters restart after it (like the app)
        if (now - startMs < 5000.0)
            return;
        if (! settled)
        {
            settled = true;
            engine.dropouts.clearCounters();
            rt::lockWaits = 0; rt::lockMisses = 0;
            rt::resetGuard();
            proxy.worst = 0.0f; proxy.late = 0;
            startMs = lastReportMs = now;
            std::cout << "  settled, counting from now" << std::endl;
            return;
        }

        if (actions)
            showAction();

        if (actions || dupTotal > 0)
            engine.dropouts.drain ([&] (const DropoutMonitor::Event& e)   // which show action was last to touch the engine?
            {
                if (e.silent || e.skipped > 0 || e.ms > e.budgetMs)
                    std::cout << "    event: " << (e.ms > e.budgetMs ? "LATE " + juce::String (e.ms, 3) + " ms" : juce::String ("SKIPPED ")) << (e.skipped ? " skipped " + juce::String (e.skipped) : juce::String())
                              << "  heaviest rack " << juce::String (e.heaviestMs, 3) << " ms  last action '" << lastAction << "' "
                              << juce::roundToInt (juce::Time::getMillisecondCounterHiRes() - lastActionMs) << " ms ago" << std::endl;
            });

        if (dupTotal > 0)
        {
            engine.updateLatencyCompensation();   // what the app's timer does all the time
            session.watchHops();
            dupAction (now);
            if (removing && engine.getNumRacks() <= 1 && dupAt == 0.0)
            {
                std::cout << "DUP TEST: " << (worstEdit == 0 ? "CLEAN" : "WITH DROPOUTS") << " (" << worstEdit << " callbacks lost in " << dupDone
                          << " edits)" << std::endl;
                std::cout.flush();
                std::_Exit (worstEdit == 0 ? 0 : 1);
            }
            return;
        }

        if (now - lastReportMs >= 10000.0)
        {
            lastReportMs = now;
            report (false);
        }

        if (now - startMs >= seconds * 1000.0)
        {
            report (true);
            std::cout.flush();
            std::_Exit (0);
        }
    }

    // --dup: edits one at a time, each judged on its own
    int dupLeft = 0, dupTotal = 0, dupDone = 0;
    double dupEveryMs = 2000.0, dupAt = 0.0;
    bool removing = false;
    struct Snap { juce::uint32 late = 0, skipped = 0, silent = 0; } snap;
    juce::String dupWhat;
    juce::uint32 snapLockWaits = 0;
    int worstEdit = 0;

    void dupAction (double now)
    {
        auto& d = engine.dropouts;

        if (dupAt != 0.0 && now - dupAt > dupEveryMs)
        {
            // judge the previous edit: everything it caused, including the plugins finishing their load
            const auto late = d.getLate() - snap.late, skipped = d.getSkipped() - snap.skipped, silent = d.getSilent() - snap.silent;
            std::cout << "  edit " << dupDone << " " << dupWhat << ": late " << late << " skipped " << skipped << " silent " << silent
                      << " pending " << session.getPendingLoads() << "  worst " << juce::String (engine.diagWorstMs.exchange (0.0f), 3) << " ms (heaviest rack " << juce::String (engine.diagWorstRackMs.exchange (0.0f), 3)
                      << ")  lock waits " << (int) (rt::lockWaits.load() - snapLockWaits)
                      << "  racks " << engine.getNumRacks() << std::endl;
            worstEdit += (int) (late + skipped + silent);
            proxy.windowWorst = 0.0f;
            dupAt = 0.0;
        }

        // a fast burst (dup-every < 1 s) does not wait for the plugins of the previous copy to load: a hand on Cmd+D does not either
        if (dupAt != 0.0 || (dupEveryMs >= 1000.0 && (session.getPendingLoads() > 0 || session.isRespreading())))
            return;

        if (dupLeft <= 0 && ! removing)
        {
            if (engine.getNumRacks() <= 1) return;
            removing = true;
        }

        snapLockWaits = rt::lockWaits.load();
        snap = { d.getLate(), d.getSkipped(), d.getSilent() };
        proxy.windowWorst = 0.0f;
        dupAt = now;
        ++dupDone;

        if (! removing)
        {
            session.duplicateRacks ({ engine.getRack (0).getId() });
            --dupLeft;
            dupWhat = "duplicate rack";
        }
        else
        {
            session.removeRack (engine.getRack (engine.getNumRacks() - 1));
            dupWhat = "remove rack";
        }
    }

    bool settled = false;
};

} // namespace stagerack
