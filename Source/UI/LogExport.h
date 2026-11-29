#pragma once

#include <JuceHeader.h>
#include "../Engine/Session.h"
#include "../Plugins/PluginManager.h"
#include "../Update/Updater.h"

/** File > Export Logs... (and SETTINGS > Updates): one zip with what we need to look at a
    problem from another computer: dropout logs, settings, latency cache, crash reports of
    StageRack, the session and a short system summary. Nothing is sent anywhere: the user
    chooses where to save it and sends it how they like. */
namespace stagerack::logexport
{
    inline juce::String systemSummary (Session& session)
    {
        auto& engine = session.getEngine();
        juce::String s;
        s << "StageRack " << update::currentVersion() << "\n"
          << "Exported " << juce::Time::getCurrentTime().toString (true, true, true, true) << "\n"
          << juce::SystemStats::getOperatingSystemName() << "  " << juce::SystemStats::getCpuModel()
          << "  " << juce::SystemStats::getNumPhysicalCpus() << " cores  " << juce::SystemStats::getMemorySizeInMegabytes() << " MB\n";
       #if JUCE_ARM
        s << "arm64\n";
       #else
        s << "x86_64\n";
       #endif

        if (auto* dev = engine.getDeviceManager().getCurrentAudioDevice())
            s << "Device: " << dev->getName() << "  " << dev->getCurrentBufferSizeSamples() << " smp  "
              << dev->getCurrentSampleRate() << " Hz\n";
        else
            s << "Device: none\n";

        s << "Session: " << session.getFile().getFullPathName() << "\n"
          << "Multicore now: " << (engine.isParallel() ? "yes" : "no") << (engine.forceParallel.load() ? " (forced)" : "") << "\n\n";

        for (int i = 0; i < engine.getNumRacks(); ++i)
        {
            auto& r = engine.getRack (i);
            s << juce::String (i + 1).paddedLeft ('0', 2) << "  " << r.name << ":";
            for (int k = 0; k < Rack::maxSlots; ++k)
                if (auto* p = r.getPlugin (k))
                    s << "  [" << p->getName() << (r.getSlot (k).bypassed.load() ? " (off)" : "") << "]";
            s << "\n";
        }
        return s;
    }

    /** Writes the zip; returns false if nothing could be written. */
    inline bool writeZip (Session& session, const juce::File& zip)
    {
        juce::ZipFile::Builder b;
        const auto data = PluginManager::getDataDirectory();

        for (auto name : { "dropouts.log", "dropouts.old.log", "StageRack.settings", "latency.xml", "plugins.xml", "scan-in-progress.txt" })
            if (auto f = data.getChildFile (name); f.existsAsFile())
                b.addFile (f, 9, juce::String ("data/") + name);

        if (auto f = session.getFile(); f.existsAsFile())
            b.addFile (f, 9, "session/" + f.getFileName());

        for (auto& f : data.findChildFiles (juce::File::findFiles, false, "Autosave*.stagerack"))
            b.addFile (f, 9, "session/" + f.getFileName());

        // crash reports of the app (and of its scanner / probe children: same executable), last 60 days
        const auto cutoff = juce::Time::getCurrentTime() - juce::RelativeTime::days (60);
        auto reports = juce::File ("~/Library/Logs/DiagnosticReports").findChildFiles (juce::File::findFiles, true, "StageRack*");
        std::sort (reports.begin(), reports.end(), [] (auto& x, auto& y) { return x.getLastModificationTime() > y.getLastModificationTime(); });

        int n = 0;
        for (auto& f : reports)
            if (f.getLastModificationTime() > cutoff && n++ < 30)
                b.addFile (f, 9, "crashes/" + f.getFileName());

        const auto summary = systemSummary (session);
        b.addEntry (std::make_unique<juce::MemoryInputStream> (juce::MemoryBlock (summary.toRawUTF8(), summary.getNumBytesAsUTF8()), true),
                    9, "system.txt", juce::Time::getCurrentTime());

        zip.deleteFile();
        juce::FileOutputStream out (zip);
        return out.openedOk() && b.writeToStream (out, nullptr) && (out.flush(), out.getStatus().wasOk());
    }

    /** Asks where to save, writes, shows the file in the Finder. */
    inline void run (Session& session)
    {
        static std::unique_ptr<juce::FileChooser> chooser;
        const auto name = "StageRack-logs-" + juce::Time::getCurrentTime().formatted ("%Y-%m-%d-%H%M") + ".zip";
        chooser = std::make_unique<juce::FileChooser> ("Export StageRack logs",
                                                       juce::File::getSpecialLocation (juce::File::userDesktopDirectory).getChildFile (name), "*.zip");

        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                | juce::FileBrowserComponent::warnAboutOverwriting,
                              [&session] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (f == juce::File())
                return;
            if (! f.hasFileExtension ("zip"))
                f = f.withFileExtension ("zip");

            if (writeZip (session, f))
                f.revealToUser();
            else
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Export Logs",
                                                        "Could not write " + f.getFullPathName());
        });
    }
}
