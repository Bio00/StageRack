#include "PluginManager.h"
#include <set>
#include "Sandbox/SandboxedPlugin.h"
#include "Sandbox/IsolationPolicy.h"
#include "CLAPPluginFormat.h"
#include "../Engine/Rack.h"
#include "../Engine/HopAligner.h"
#include <sys/sysctl.h>

namespace stagerack
{

/** True when this (universal) app runs under Rosetta, e.g. "Open using Rosetta"
    to host Intel-only plugins. */
static bool isRunningUnderRosetta()
{
    int translated = 0;
    size_t size = sizeof (translated);
    return sysctlbyname ("sysctl.proc_translated", &translated, &size, nullptr, 0) == 0 && translated == 1;
}

/** The hop belongs to the plugin type: the same key for the scanned description and for the
    one an instance reports (their identifier strings can differ). */
static juce::String hopKey (const juce::PluginDescription& d)
{
    return d.pluginFormatName + "|" + d.manufacturerName + "|" + d.name;
}

//==============================================================================
/** Scans one plugin file/identifier in a child process. */
class OutOfProcessScanner final : public juce::KnownPluginList::CustomScanner
{
public:
    bool findPluginTypesFor (juce::AudioPluginFormat& format,
                             juce::OwnedArray<juce::PluginDescription>& result,
                             const juce::String& fileOrIdentifier) override
    {
        const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
        juce::TemporaryFile out (".xml");

        juce::ChildProcess child;
        juce::StringArray args { exe.getFullPathName(), PluginManager::scanArgument,
                                 format.getName(), fileOrIdentifier,
                                 out.getFile().getFullPathName() };

        // A universal child would start as arm64 and could not load the Intel-only
        // plugins this Rosetta instance is able to host: keep it on the same architecture.
        if (isRunningUnderRosetta())
        {
            args.insert (0, "-x86_64");
            args.insert (0, "/usr/bin/arch");
        }

        if (! child.start (args, 0))
            return true; // could not launch: don't blacklist the plugin

        constexpr int timeoutMs = 60000;
        const auto startMs = juce::Time::getMillisecondCounter();

        while (child.isRunning())
        {
            if (shouldExit())
            {
                child.kill();
                return true;
            }

            if (juce::Time::getMillisecondCounter() - startMs > (juce::uint32) timeoutMs)
            {
                child.kill();
                return false; // hung -> blacklist
            }

            juce::Thread::sleep (20);
        }

        // A complete result file counts even if the child crashed afterwards: many plugins
        // crash in their static destructors when unloaded, which is harmless for us.
        if (auto xml = juce::parseXML (out.getFile()); xml != nullptr && xml->hasTagName ("PLUGINS"))
        {
            for (auto* e : xml->getChildIterator())
            {
                auto d = std::make_unique<juce::PluginDescription>();

                if (d->loadFromXml (*e))
                    result.add (d.release());
            }

            return true;
        }

        return false; // crashed or hung while scanning -> blacklist
    }
};

//==============================================================================
PluginManager::PluginManager()
{
    addAllFormats (formatManager);

    juce::PropertiesFile::Options opts;
    opts.applicationName = "StageRack";
    opts.filenameSuffix = ".settings";
    opts.folderName = "StageRack";
    opts.osxLibrarySubFolder = "Application Support";
    // STAGERACK_DATA_DIR: a separate data folder (tests next to a running copy of the app)
    settings = std::getenv ("STAGERACK_DATA_DIR") != nullptr
                 ? std::make_unique<juce::PropertiesFile> (getDataDirectory().getChildFile ("StageRack.settings"), opts)
                 : std::make_unique<juce::PropertiesFile> (opts);

    if (auto xml = juce::parseXML (getDataDirectory().getChildFile ("plugins.xml")))
        knownList.recreateFromXml (*xml);

    knownList.setCustomScanner (std::make_unique<OutOfProcessScanner>());
    knownList.addChangeListener (this);

    if (auto xml = juce::parseXML (getDataDirectory().getChildFile ("latency.xml")))
        for (auto* e : xml->getChildIterator())
        {
            if (e->hasTagName ("H"))
                hops[e->getStringAttribute ("type")] = e->getIntAttribute ("hop", hopUnknown);
            else
                latencies[e->getStringAttribute ("id")] = (float) e->getDoubleAttribute ("ms", latencyUnknown);
        }
}

PluginManager::~PluginManager()
{
    *alive = false;
    stopLatencyProbe();
    hopProbe = nullptr;
    knownList.removeChangeListener (this);
    saveList();
    saveLatencies();
}

void PluginManager::saveAll()
{
    stopLatencyProbe();
    hopProbe = nullptr;   // quitting: creations still waiting for it are dropped
    saveList();
    saveLatencies();
    settings->saveIfNeeded();
}

juce::File PluginManager::getDataDirectory()
{
    auto dir = std::getenv ("STAGERACK_DATA_DIR") != nullptr
                 ? juce::File (juce::String::fromUTF8 (std::getenv ("STAGERACK_DATA_DIR")))
                 : juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                       .getChildFile ("Application Support/StageRack");
    dir.createDirectory();
    return dir;
}

juce::File PluginManager::getDeadMansPedalFile() const
{
    return getDataDirectory().getChildFile ("scan-in-progress.txt");
}

juce::String PluginManager::applyInsertDefaults (juce::AudioPluginInstance& p)
{
    struct Rule { const char* plugin; const char* parameter; float value; };
    static const std::vector<Rule> rules { { "EverClean", "Active", 1.0f } };

    juce::String changed;
    const auto name = p.getPluginDescription().name;

    for (auto& rule : rules)
        if (name.containsIgnoreCase (rule.plugin))
            for (auto* prm : p.getParameters())
                if (prm->getName (64).equalsIgnoreCase (rule.parameter) && prm->getValue() != rule.value)
                {
                    prm->setValueNotifyingHost (rule.value);
                    changed << rule.parameter << " = " << prm->getCurrentValueAsText() << " ";
                }

    return changed.trim();
}

void PluginManager::addAllFormats (juce::AudioPluginFormatManager& fm)
{
    juce::addDefaultFormatsToManager (fm);
    fm.addFormat (std::make_unique<CLAPPluginFormat>());
}

void PluginManager::changeListenerCallback (juce::ChangeBroadcaster*)
{
    saveList();
}

void PluginManager::saveList()
{
    if (auto xml = knownList.createXml())
        xml->writeTo (getDataDirectory().getChildFile ("plugins.xml"));
}

void PluginManager::createPlugin (const juce::PluginDescription& desc, double sampleRate, int blockSize, Callback cb)
{
    // First instance of this type: its hop is measured in a child process before the app
    // creates (and runs) one. A few seconds, once per plugin type.
    if (getHopSamples (desc) == hopUnknown)
    {
        std::weak_ptr<bool> weakAlive = alive;
        requestHopProbe (desc, [this, weakAlive, desc, sampleRate, blockSize, cb = std::move (cb)]() mutable
        {
            if (auto a = weakAlive.lock(); a != nullptr && *a)
                createPluginNow (desc, sampleRate, blockSize, std::move (cb));
        });
        return;
    }

    createPluginNow (desc, sampleRate, blockSize, std::move (cb));
}

void PluginManager::createPluginNow (const juce::PluginDescription& desc, double sampleRate, int blockSize, Callback cb)
{
    if (sandbox::IsolationPolicy::shouldIsolate (desc, isCrashOnLoad (desc)))
    {
        // a crash there only takes the child down
        sandbox::SandboxedPlugin::createAsync (desc, sampleRate, blockSize, std::move (cb));
        return;
    }

    if (isCrashOnLoad (desc))
    {
        cb (nullptr, crashOnLoadError);
        return;
    }

    // One at a time, so the marker names the plugin actually being created (JUCE posts each
    // creation as a message: several queued at once would all be "loading" when one crashes).
    creations.push_back ({ desc, sampleRate, blockSize, std::move (cb) });

    if (! creating)
        startNextCreation();
}

void PluginManager::startNextCreation()
{
    if (creating || creations.empty())
        return;

    creating = true;
    const auto desc = creations.front().desc;   // copies: the callback may run (and pop) before this returns
    const auto sampleRate = creations.front().sampleRate;
    const auto blockSize = creations.front().blockSize;

    if (auto xml = desc.createXml())
        xml->writeTo (getLoadingMarkerFile());   // a few hundred bytes, before any of its code runs

    std::weak_ptr<bool> weakAlive = alive;

    formatManager.createPluginInstanceAsync (desc, sampleRate, blockSize,
        [this, weakAlive] (std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& err) mutable
        {
            auto shared = std::make_shared<std::unique_ptr<juce::AudioPluginInstance>> (std::move (p));

            auto deliver = [this, weakAlive, shared, err]
            {
                auto a = weakAlive.lock();
                if (a == nullptr || ! *a || creations.empty())
                    return;

                getLoadingMarkerFile().deleteFile();
                auto cb = std::move (creations.front().cb);
                creations.pop_front();
                creating = false;

                // the next one from the message loop, not from inside this plugin's creation
                juce::MessageManager::callAsync ([this, weakAlive]
                {
                    if (auto al = weakAlive.lock(); al != nullptr && *al)
                        startNextCreation();
                });

                cb (std::move (*shared), err);
            };

            if (juce::MessageManager::getInstance()->isThisTheMessageThread())
                deliver();
            else
                juce::MessageManager::callAsync (std::move (deliver));
        });
}

juce::File PluginManager::getLoadingMarkerFile()
{
    return getDataDirectory().getChildFile ("loading-plugin.xml");
}

/** Plugins delivered in one package crash together (all the AU of a shell plugin version:
    the crash is in the shell's licence engine): same format, maker and version (VST3: same file). */
static juce::String packageKey (const juce::PluginDescription& d)
{
    if (d.version.isEmpty())
        return {};

    return "package|" + d.pluginFormatName + "|" + d.manufacturerName + "|" + d.version
           + (d.pluginFormatName == "VST3" ? "|" + d.fileOrIdentifier : juce::String());
}

bool PluginManager::isCrashOnLoad (const juce::PluginDescription& d) const
{
    const auto list = juce::StringArray::fromLines (settings->getValue ("crashOnLoad"));
    const auto pkg = packageKey (d);
    return list.contains (hopKey (d)) || (pkg.isNotEmpty() && list.contains (pkg));
}

void PluginManager::setCrashOnLoad (const juce::PluginDescription& d, bool crashes)
{
    auto list = juce::StringArray::fromLines (settings->getValue ("crashOnLoad"));
    list.removeEmptyStrings();
    const auto before = list;

    for (const auto& key : { hopKey (d), packageKey (d) })
    {
        if (key.isEmpty())
            continue;

        if (crashes)
            list.addIfNotAlreadyThere (key);
        else
            list.removeString (key);
    }

    if (list == before)
        return;

    if (list.isEmpty())
        settings->removeValue ("crashOnLoad");
    else
        settings->setValue ("crashOnLoad", list.joinIntoString ("\n"));

    settings->saveIfNeeded();
}

juce::Array<juce::PluginDescription> PluginManager::takeCrashedWhileLoading()
{
    juce::Array<juce::PluginDescription> result;
    const auto f = getLoadingMarkerFile();

    if (auto xml = juce::parseXML (f))
    {
        juce::PluginDescription d;
        if (d.loadFromXml (*xml))
            result.add (d);
    }

    f.deleteFile();
    return result;
}

void PluginManager::clearLoadingMarker()
{
    getLoadingMarkerFile().deleteFile();
}

std::optional<juce::PluginDescription> PluginManager::findKnown (const juce::PluginDescription& saved) const
{
    const auto types = knownList.getTypes();

    for (auto& t : types)
        if (t.isDuplicateOf (saved))
            return t;

    for (auto& t : types)
        if (t.pluginFormatName == saved.pluginFormatName && t.name == saved.name && t.manufacturerName == saved.manufacturerName)
            return t;

    if (saved.fileOrIdentifier.isNotEmpty())
        return saved;

    return std::nullopt;
}

//==============================================================================
/** Background thread: runs "StageRack --probe-latency <desc.xml> <out.xml>" children, a few at a time. */
class PluginManager::LatencyProbe final : public juce::Thread
{
public:
    LatencyProbe (PluginManager& o, juce::Array<juce::PluginDescription> todo)
        : juce::Thread ("Latency probe"), owner (o), pending (std::move (todo)), total (pending.size()) {}

    ~LatencyProbe() override { stopThread (4000); }

    std::atomic<int> done { 0 };
    const int total;

    void run() override
    {
        struct Job
        {
            juce::PluginDescription desc;
            std::unique_ptr<juce::ChildProcess> child;
            std::unique_ptr<juce::TemporaryFile> in, out;
            juce::uint32 start = 0;
        };

        std::vector<Job> running;
        constexpr int parallel = 3;
        constexpr juce::uint32 timeoutMs = 30000;
        int next = 0;

        while (! threadShouldExit() && (next < pending.size() || ! running.empty()))
        {
            while ((int) running.size() < parallel && next < pending.size())
            {
                Job job;
                job.desc = pending[next++];
                job.in = std::make_unique<juce::TemporaryFile> (".xml");
                job.out = std::make_unique<juce::TemporaryFile> (".xml");
                job.child = startProbeChild (job.desc, job.in->getFile(), job.out->getFile());

                if (job.child == nullptr)
                {
                    owner.setLatency (job.desc, latencyFailed);
                    ++done;
                    continue;
                }

                job.start = juce::Time::getMillisecondCounter();
                running.push_back (std::move (job));
            }

            for (auto it = running.begin(); it != running.end();)
            {
                const bool timedOut = juce::Time::getMillisecondCounter() - it->start > timeoutMs;

                if (it->child->isRunning() && ! timedOut)
                {
                    ++it;
                    continue;
                }

                if (timedOut)
                    it->child->kill();

                const auto result = readProbeResult (it->out->getFile());
                owner.setLatency (it->desc, result.ms);
                owner.setHop (it->desc, result.hop);
                ++done;
                it = running.erase (it);
            }

            wait (30);
        }

        for (auto& j : running)
            j.child->kill();

        owner.saveLatencies();
    }

private:
    PluginManager& owner;
    juce::Array<juce::PluginDescription> pending;
};

std::unique_ptr<juce::ChildProcess> PluginManager::startProbeChild (const juce::PluginDescription& desc,
                                                                    const juce::File& in, const juce::File& out)
{
    desc.createXml()->writeTo (in);
    const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    juce::StringArray args { exe.getFullPathName(), latencyArgument, in.getFullPathName(), out.getFullPathName() };

    if (isRunningUnderRosetta())
    {
        args.insert (0, "-x86_64");
        args.insert (0, "/usr/bin/arch");
    }

    auto child = std::make_unique<juce::ChildProcess>();
    return child->start (args, 0) ? std::move (child) : nullptr;
}

PluginManager::ProbeResult PluginManager::readProbeResult (const juce::File& out)
{
    ProbeResult r { latencyFailed, hopFailed };   // no file: the child crashed, hung or could not load it

    if (auto xml = juce::parseXML (out); xml != nullptr && xml->hasTagName ("LATENCY"))
    {
        r.ms = (float) (1000.0 * xml->getIntAttribute ("samples") / juce::jmax (1.0, xml->getDoubleAttribute ("rate", 48000.0)));
        r.hop = xml->getIntAttribute ("hop", hopFailed);
    }
    else if (xml != nullptr && xml->hasTagName ("CREATING"))
    {
        r.crashedCreating = true;   // died (or hung) inside the plugin's creation
    }

    return r;
}

//==============================================================================
/** Background thread: measures the hop of plugin types the app is about to create for the
    first time, in "--probe-latency" children (a few at a time), then lets their creation go on
    (message thread). Requests for a type already being measured wait for the same child. */
class PluginManager::HopProbe final : public juce::Thread
{
public:
    explicit HopProbe (PluginManager& o) : juce::Thread ("Hop probe"), owner (o) { startThread (juce::Thread::Priority::normal); }

    ~HopProbe() override
    {
        signalThreadShouldExit();
        wake.signal();
        stopThread (4000);
    }

    /** Message thread. `then` runs on the message thread once the type's hop is known. */
    void request (const juce::PluginDescription& d, std::function<void()> then)
    {
        {
            const juce::ScopedLock sl (lock);
            auto& waiting = waiters[hopKey (d)];
            waiting.push_back (std::move (then));

            if (waiting.size() == 1)
                queue.add (d);
        }

        wake.signal();
    }

    void run() override
    {
        struct Job
        {
            juce::PluginDescription desc;
            std::unique_ptr<juce::ChildProcess> child;
            std::unique_ptr<juce::TemporaryFile> in, out;
            juce::uint32 start = 0;
        };

        std::vector<Job> running;
        constexpr int parallel = 3;
        constexpr juce::uint32 timeoutMs = 20000;

        while (! threadShouldExit())
        {
            for (;;)
            {
                juce::PluginDescription d;

                {
                    const juce::ScopedLock sl (lock);
                    if ((int) running.size() >= parallel || queue.isEmpty())
                        break;
                    d = queue.removeAndReturn (0);
                }

                Job job;
                job.desc = d;
                job.in = std::make_unique<juce::TemporaryFile> (".xml");
                job.out = std::make_unique<juce::TemporaryFile> (".xml");
                job.child = startProbeChild (d, job.in->getFile(), job.out->getFile());
                job.start = juce::Time::getMillisecondCounter();

                if (job.child == nullptr)
                    finish (d, { latencyFailed, hopFailed });
                else
                    running.push_back (std::move (job));
            }

            for (auto it = running.begin(); it != running.end();)
            {
                const bool timedOut = juce::Time::getMillisecondCounter() - it->start > timeoutMs;

                if (it->child->isRunning() && ! timedOut)
                {
                    ++it;
                    continue;
                }

                if (timedOut)
                    it->child->kill();

                auto result = readProbeResult (it->out->getFile());
                result.crashedCreating = result.crashedCreating && ! timedOut;   // slow (licence dialog...) is not a crash

                if (result.crashedCreating && retried.insert (hopKey (it->desc)).second)
                {
                    // once more before believing it: a rare crash at creation (De-Feedback) is not this
                    const juce::ScopedLock sl (lock);
                    queue.add (it->desc);
                }
                else
                {
                    finish (it->desc, result);
                }

                it = running.erase (it);
            }

            if (running.empty())
                wake.wait (-1);
            else
                wait (20);
        }

        for (auto& j : running)
            j.child->kill();
    }

private:
    void finish (const juce::PluginDescription& d, ProbeResult r)
    {
        owner.setHop (d, r.hop);

        if (r.crashedCreating)
        {
            // twice in a row in the child: creating it in the app would take the app down
            juce::MessageManager::callAsync ([o = &owner, weakAlive = std::weak_ptr<bool> (owner.alive), d]
            {
                if (auto a = weakAlive.lock(); a != nullptr && *a)
                    o->setCrashOnLoad (d, true);
            });
        }

        if (r.ms >= 0.0f && owner.getLatencyMs (d) == latencyUnknown)
            owner.setLatency (d, r.ms);

        if (std::getenv ("STAGERACK_LOG_ALIGN") != nullptr)
            std::printf ("    [hop probe] %s: hop %d samples\n", d.name.toRawUTF8(), r.hop);

        std::vector<std::function<void()>> then;

        {
            const juce::ScopedLock sl (lock);
            if (auto it = waiters.find (hopKey (d)); it != waiters.end())
            {
                then = std::move (it->second);
                waiters.erase (it);
            }
        }

        std::weak_ptr<bool> weakAlive = owner.alive;
        auto* o = &owner;
        juce::MessageManager::callAsync ([o, weakAlive, fns = std::move (then)]
        {
            auto a = weakAlive.lock();
            if (a == nullptr || ! *a)
                return;

            o->saveLatencies();

            for (auto& f : fns)
                f();
        });
    }

    PluginManager& owner;
    juce::CriticalSection lock;
    juce::Array<juce::PluginDescription> queue;
    std::map<juce::String, std::vector<std::function<void()>>> waiters;
    std::set<juce::String> retried;   // probe thread only
    juce::WaitableEvent wake;
};

void PluginManager::requestHopProbe (const juce::PluginDescription& d, std::function<void()> then)
{
    if (hopProbe == nullptr)
        hopProbe = std::make_unique<HopProbe> (*this);

    hopProbe->request (d, std::move (then));
}

int PluginManager::getHopSamples (const juce::PluginDescription& d) const
{
    const juce::ScopedLock sl (latencyLock);
    const auto it = hops.find (hopKey (d));
    return it != hops.end() ? it->second : hopUnknown;
}

void PluginManager::setHop (const juce::PluginDescription& d, int samples)
{
    if (samples == hopUnknown)
        return;

    const juce::ScopedLock sl (latencyLock);
    auto& v = hops[hopKey (d)];

    if (v != samples)
    {
        v = samples;
        latenciesDirty = true;
    }
}

float PluginManager::getLatencyMs (const juce::PluginDescription& d) const
{
    const juce::ScopedLock sl (latencyLock);
    const auto it = latencies.find (d.createIdentifierString());
    return it != latencies.end() ? it->second : latencyUnknown;
}

void PluginManager::setLatency (const juce::PluginDescription& d, float ms)
{
    const juce::ScopedLock sl (latencyLock);
    auto& v = latencies[d.createIdentifierString()];

    if (v != ms)
    {
        v = ms;
        latenciesDirty = true;
    }
}

void PluginManager::recordLatency (const juce::PluginDescription& d, int samples, double sampleRate)
{
    if (sampleRate <= 0.0 || samples < 0)
        return;

    const auto ms = (float) (1000.0 * samples / sampleRate);

    if (std::abs (getLatencyMs (d) - ms) > 0.001f)
    {
        setLatency (d, ms);
        saveLatencies();
    }
}

void PluginManager::saveLatencies()
{
    juce::XmlElement root ("LATENCIES");

    {
        const juce::ScopedLock sl (latencyLock);

        if (! latenciesDirty)
            return;

        for (auto& [id, ms] : latencies)
        {
            auto* e = root.createNewChildElement ("P");
            e->setAttribute ("id", id);
            e->setAttribute ("ms", ms);
        }

        for (auto& [type, hop] : hops)
        {
            auto* e = root.createNewChildElement ("H");
            e->setAttribute ("type", type);
            e->setAttribute ("hop", hop);
        }

        latenciesDirty = false;
    }

    root.writeTo (getDataDirectory().getChildFile ("latency.xml"));
}

int PluginManager::getNumUnknownLatencies() const
{
    int n = 0;

    for (auto& d : knownList.getTypes())
        if (getLatencyMs (d) == latencyUnknown && ! d.isInstrument)   // instruments are never probed
            ++n;

    return n;
}

void PluginManager::startLatencyProbe()
{
    if (isProbingLatency())
        return;

    juce::Array<juce::PluginDescription> todo;

    for (auto& d : knownList.getTypes())
        if (getLatencyMs (d) == latencyUnknown && ! d.isInstrument)
            todo.add (d);

    if (todo.isEmpty())
        return;

    latencyProbe = std::make_unique<LatencyProbe> (*this, std::move (todo));
    latencyProbe->startThread (juce::Thread::Priority::low);
}

void PluginManager::stopLatencyProbe()
{
    latencyProbe = nullptr;
}

bool PluginManager::isProbingLatency() const
{
    return latencyProbe != nullptr && latencyProbe->isThreadRunning();
}

std::pair<int, int> PluginManager::getLatencyProbeProgress() const
{
    if (latencyProbe == nullptr)
        return { 0, 0 };

    return { latencyProbe->done.load(), latencyProbe->total };
}

int PluginManager::runLatencyProbeChild (const juce::StringArray& args)
{
    const auto idx = args.indexOf (latencyArgument);

    if (idx < 0 || args.size() < idx + 3)
        return 2;

    juce::PluginDescription desc;

    if (auto xml = juce::parseXML (juce::File (args[idx + 1])); xml == nullptr || ! desc.loadFromXml (*xml))
        return 3;

    juce::AudioPluginFormatManager fm;
    addAllFormats (fm);

    // if this process dies before the result below, the parent knows it was the creation
    const juce::File outFile (args[idx + 2]);
    juce::XmlElement ("CREATING").writeTo (outFile);

    constexpr double rate = 48000.0;
    constexpr int block = 64;
    juce::String error;
    auto p = fm.createPluginInstance (desc, rate, block, error);

    if (p == nullptr)
    {
        outFile.deleteFile();   // could not load: not a crash
        return 4;
    }

    juce::XmlElement ("CREATED").writeTo (outFile);
    Rack::configurePlugin (*p, rate, block);
    applyInsertDefaults (*p);   // EverClean: its hop only runs while "Active"

    // a few blocks of silence: some plugins only settle their reported latency once running
    juce::AudioBuffer<float> buffer (juce::jmax (2, p->getTotalNumInputChannels(), p->getTotalNumOutputChannels()), block);
    juce::MidiBuffer midi;

    for (int i = 0; i < 8; ++i)
    {
        buffer.clear();
        p->processBlock (buffer, midi);
    }

    const auto latency = p->getLatencySamples();

    // Hop: a "none" keeps the app from ever running a new instance of this type to measure
    // it, so look three times before saying so, with three block sizes (a hop that is not a
    // multiple of the block gives uneven gaps; a busy machine can hide a few spikes).
    int hop = 0;
    for (const int bs : { 16, 32, 64 })
        if (hop == 0)
            hop = HopAligner::detectAndAlign (*p, bs, [] (int) { return 0; }, [] { return (juce::uint64) 0; }).hopCalls * bs;

    juce::XmlElement root ("LATENCY");
    root.setAttribute ("samples", latency);
    root.setAttribute ("rate", rate);
    root.setAttribute ("hop", hop);
    return root.writeTo (outFile) ? 0 : 5;
}

//==============================================================================
int PluginManager::runScannerChild (const juce::StringArray& args)
{
    const auto idx = args.indexOf (scanArgument);

    if (idx < 0 || args.size() < idx + 4)
        return 2;

    const auto formatName = args[idx + 1];
    const auto identifier = args[idx + 2];
    const juce::File outFile (args[idx + 3]);

    juce::AudioPluginFormatManager fm;
    addAllFormats (fm);

    for (auto* format : fm.getFormats())
    {
        if (format->getName() != formatName)
            continue;

        juce::OwnedArray<juce::PluginDescription> found;
        format->findAllTypesForFile (found, identifier);

        juce::XmlElement root ("PLUGINS");
        for (auto* d : found)
            root.addChildElement (d->createXml().release());

        return root.writeTo (outFile) ? 0 : 3;
    }

    return 4;
}

} // namespace stagerack
