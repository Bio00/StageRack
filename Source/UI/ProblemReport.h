#pragma once

#include <JuceHeader.h>
#include "../Engine/Session.h"
#include "../Plugins/PluginManager.h"
#include "../Update/Updater.h"
#include "Theme.h"

/** Help > Report a Problem... : builds a short report (version, Mac, audio device, plugin names, the end of
    the dropout log, the latest crash), removes what identifies the user (home folder, user and computer name,
    session file name), SHOWS it, and only then lets the user copy it, save it as a zip, or open a pre-filled
    GitHub issue in the browser. Nothing leaves the Mac by itself: no telemetry, no background upload.

    What is never included: the session, the settings file, audio, recorded files, plugin states. */
namespace stagerack::problemreport
{
    inline const char* issuesUrl() { return "https://github.com/Bio00/StageRack/issues/new"; }

    /** Removes the user's home folder, user name and computer name from a text. */
    inline juce::String anonymise (juce::String s, const juce::String& sessionFileName = {})
    {
        const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName();
        const auto user = home.fromLastOccurrenceOf ("/", false, false);
        s = s.replace (home, "~");
        if (user.length() >= 3)
            s = s.replace ("/Users/" + user, "~").replace ("/Users/" + user.toLowerCase(), "~");
        if (const auto computer = juce::SystemStats::getComputerName(); computer.length() >= 3)
            s = s.replace (computer, "<computer>");
        if (sessionFileName.length() >= 3)
            s = s.replace (sessionFileName, "<session>");
        return s;
    }

    inline juce::File latestCrashReport()
    {
        auto reports = juce::File ("~/Library/Logs/DiagnosticReports").findChildFiles (juce::File::findFiles, true, "StageRack*");
        const auto cutoff = juce::Time::getCurrentTime() - juce::RelativeTime::days (30);
        juce::File best;
        for (auto& f : reports)
            if (f.getLastModificationTime() > cutoff && (best == juce::File() || f.getLastModificationTime() > best.getLastModificationTime()))
                best = f;
        return best;
    }

    inline juce::String tail (const juce::File& f, int lines)
    {
        if (! f.existsAsFile())
            return {};
        auto all = juce::StringArray::fromLines (f.loadFileAsString());
        all.removeEmptyStrings();
        juce::StringArray out;
        for (int i = juce::jmax (0, all.size() - lines); i < all.size(); ++i)
            out.add (all[i]);
        return out.joinIntoString ("\n");
    }

    /** The report, already anonymised. */
    inline juce::String build (Session& session)
    {
        auto& engine = session.getEngine();
        const auto sessionName = session.getFile().getFileName();
        juce::String s;
        s << "StageRack " << update::currentVersion() << "\n"
          << juce::SystemStats::getOperatingSystemName() << " | " << juce::SystemStats::getCpuModel() << " | "
          << juce::SystemStats::getNumPhysicalCpus() << " cores | " << juce::SystemStats::getMemorySizeInMegabytes() << " MB"
         #if JUCE_ARM
          << " | arm64\n";
         #else
          << " | x86_64\n";
         #endif

        if (auto* dev = engine.getDeviceManager().getCurrentAudioDevice())
            s << "Audio device: " << dev->getName() << ", " << dev->getCurrentBufferSizeSamples() << " samples, "
              << dev->getCurrentSampleRate() << " Hz\n";
        else
            s << "Audio device: none\n";

        s << "Racks: " << engine.getNumRacks() << ", multicore now: " << (engine.isParallel() ? "yes" : "no") << "\n";

        juce::StringArray names;
        for (int i = 0; i < engine.getNumRacks(); ++i)
            for (int k = 0; k < Rack::maxSlots; ++k)
                if (auto* p = engine.getRack (i).getPlugin (k))
                    names.addIfNotAlreadyThere (p->getName());
        names.sort (true);
        s << "Plugins in use (" << names.size() << "): " << names.joinIntoString (", ") << "\n";

        const auto data = PluginManager::getDataDirectory();

        if (auto t = tail (data.getChildFile ("dropouts.log"), 25); t.isNotEmpty())
            s << "\n--- dropouts.log (end) ---\n" << t << "\n";

        if (auto t = tail (data.getChildFile ("crashes.log"), 12); t.isNotEmpty())
            s << "\n--- crashes.log (end) ---\n" << t << "\n";

        if (auto crash = latestCrashReport(); crash != juce::File())
            s << "\n--- latest macOS crash report: " << crash.getFileName() << " (" << crash.getLastModificationTime().toString (true, true) << ") ---\n"
              << "(the full file is added to the zip made with \"Save report...\")\n";

        return anonymise (s, sessionName);
    }

    inline bool writeZip (Session& session, const juce::String& report, const juce::File& zip)
    {
        juce::ZipFile::Builder b;
        b.addEntry (std::make_unique<juce::MemoryInputStream> (juce::MemoryBlock (report.toRawUTF8(), report.getNumBytesAsUTF8()), true),
                    9, "report.txt", juce::Time::getCurrentTime());

        if (auto crash = latestCrashReport(); crash != juce::File())
        {
            const auto text = anonymise (crash.loadFileAsString(), session.getFile().getFileName());
            b.addEntry (std::make_unique<juce::MemoryInputStream> (juce::MemoryBlock (text.toRawUTF8(), text.getNumBytesAsUTF8()), true),
                        9, "crash/" + crash.getFileName(), crash.getLastModificationTime());
        }

        zip.deleteFile();
        juce::FileOutputStream out (zip);
        return out.openedOk() && b.writeToStream (out, nullptr) && (out.flush(), out.getStatus().wasOk());
    }

    class Content final : public juce::Component
    {
    public:
        Content (Session& s, juce::String reportText) : session (s), report (std::move (reportText))
        {
            intro.setText ("Describe what happened and what you expected. Below is EVERYTHING that would be shared: nothing else is "
                           "sent, and nothing is sent by this window itself. Computer name, user name and file paths are already removed. "
                           "A GitHub issue is public.", juce::dontSendNotification);
            intro.setFont (theme::font (12.0f));
            intro.setJustificationType (juce::Justification::topLeft);
            addAndMakeVisible (intro);

            what.setMultiLine (true, true);
            what.setReturnKeyStartsNewLine (true);
            what.setTextToShowWhenEmpty ("What happened? (optional)", juce::Colours::grey);
            addAndMakeVisible (what);

            preview.setMultiLine (true, false);
            preview.setReadOnly (true);
            preview.setCaretVisible (false);
            preview.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 11.0f, juce::Font::plain));
            preview.setText (report, false);
            addAndMakeVisible (preview);

            issue.setButtonText ("Open GitHub issue");
            issue.onClick = [this] { openIssue(); };
            copy.setButtonText ("Copy report");
            copy.onClick = [] {};
            copy.onClick = [this] { juce::SystemClipboard::copyTextToClipboard (compose()); };
            save.setButtonText ("Save report (zip)...");
            save.onClick = [this] { saveZip(); };
            for (auto* b : { &issue, &copy, &save })
                addAndMakeVisible (*b);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (12);
            intro.setBounds (r.removeFromTop (58));
            what.setBounds (r.removeFromTop (110));
            r.removeFromTop (8);
            auto buttons = r.removeFromBottom (30);
            r.removeFromBottom (8);
            preview.setBounds (r);
            issue.setBounds (buttons.removeFromLeft (150));
            buttons.removeFromLeft (8);
            copy.setBounds (buttons.removeFromLeft (110));
            buttons.removeFromLeft (8);
            save.setBounds (buttons.removeFromLeft (160));
        }

    private:
        juce::String compose() const
        {
            return (what.getText().trim().isNotEmpty() ? what.getText().trim() + "\n\n" : juce::String()) + report;
        }

        void openIssue()
        {
            // the browser URL is short: the start of the report goes in it, the whole report is on the clipboard
            auto body = what.getText().trim();
            if (body.isNotEmpty())
                body << "\n\n";
            body << "```\n" << report.substring (0, 3500) << (report.length() > 3500 ? "\n[...cut: paste the full report here]" : "") << "\n```\n";
            juce::SystemClipboard::copyTextToClipboard (compose());

            auto url = juce::URL (issuesUrl()).withParameter ("title", "Problem report: ").withParameter ("body", body);
            url.launchInDefaultBrowser();
        }

        void saveZip()
        {
            const auto name = "StageRack-report-" + juce::Time::getCurrentTime().formatted ("%Y-%m-%d-%H%M") + ".zip";
            chooser = std::make_unique<juce::FileChooser> ("Save the report",
                                                           juce::File::getSpecialLocation (juce::File::userDesktopDirectory).getChildFile (name), "*.zip");
            chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                    | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [this, safe = juce::Component::SafePointer<Content> (this)] (const juce::FileChooser& fc)
            {
                if (safe == nullptr)
                    return;
                auto f = fc.getResult();
                if (f == juce::File())
                    return;
                if (! f.hasFileExtension ("zip"))
                    f = f.withFileExtension ("zip");
                if (writeZip (session, compose(), f))
                    f.revealToUser();
                else
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Report", "Could not write " + f.getFullPathName());
            });
        }

        Session& session;
        juce::String report;
        juce::Label intro;
        juce::TextEditor what, preview;
        juce::TextButton issue, copy, save;
        std::unique_ptr<juce::FileChooser> chooser;
    };

    inline void run (Session& session)
    {
        auto* c = new Content (session, build (session));
        c->setSize (680, 560);

        juce::DialogWindow::LaunchOptions o;
        o.content.setOwned (c);
        o.dialogTitle = "Report a problem";
        o.dialogBackgroundColour = theme::panel;
        o.escapeKeyTriggersCloseButton = true;
        o.useNativeTitleBar = true;
        o.resizable = false;
        o.launchAsync();
    }
}
