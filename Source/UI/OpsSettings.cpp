#include "OpsSettings.h"
#include "Theme.h"
#include "../Engine/Guardian.h"
#include "../Engine/ShowMode.h"
#include "../Plugins/PluginManager.h"

namespace stagerack
{

namespace
{
    int textHeight (juce::Label& l, int w)
    {
        juce::AttributedString s;
        s.append (l.getText(), l.getFont());
        juce::TextLayout tl;
        tl.createLayout (s, (float) juce::jmax (60, w) - 14.0f);
        return (int) std::ceil (tl.getHeight()) + 6;
    }

    void addNote (juce::Component& parent, juce::Label& l, const juce::String& text)
    {
        l.setText (text, juce::dontSendNotification);
        l.setFont (theme::font (12.0f));
        l.setColour (juce::Label::textColourId, theme::textDim);
        parent.addAndMakeVisible (l);
    }

    void addHeading (juce::Component& parent, juce::Label& l, const juce::String& text)
    {
        l.setText (text, juce::dontSendNotification);
        l.setFont (theme::font (13.0f, true));
        l.setColour (juce::Label::textColourId, theme::accent);
        parent.addAndMakeVisible (l);
    }

    void addToggle (juce::Component& parent, juce::ToggleButton& t, const juce::String& text, bool on, const juce::String& tip = {})
    {
        t.setButtonText (text);
        t.setToggleState (on, juce::dontSendNotification);
        t.setTooltip (tip);
        parent.addAndMakeVisible (t);
    }

    void fillCombo (juce::ComboBox& c, const std::vector<int>& values, int current, const juce::String& unit)
    {
        int sel = 1;
        for (size_t i = 0; i < values.size(); ++i)
        {
            c.addItem (juce::String (values[i]) + " " + unit, (int) i + 1);
            if (values[i] == current) sel = (int) i + 1;
        }
        c.setSelectedId (sel, juce::dontSendNotification);
    }

    int comboValue (juce::ComboBox& c, const std::vector<int>& values)
    {
        return values[(size_t) juce::jlimit (0, (int) values.size() - 1, c.getSelectedId() - 1)];
    }

    const std::vector<int> delays { 1, 2, 3, 5, 10, 15, 30, 60 };
    const std::vector<int> maxes { 2, 3, 4, 5, 8, 10 };
    const std::vector<int> windows { 1, 2, 5, 10, 30, 60 };
}

//==============================================================================
CrashRestartPanel::CrashRestartPanel (juce::PropertiesFile& p) : props (p)
{
    const auto s = guardian::Settings::load (props);

    addHeading (*this, title, "RESTART AFTER A CRASH");
    addNote (*this, note, "A small helper watches StageRack. If it dies without a normal quit (a crash, not Cmd+Q) it reopens "
                          "the app by itself with the last session (the autosave is restored without asking), so a crashed "
                          "plugin costs seconds, not the show. Changes apply at once.");
    addToggle (*this, enabled, "Reopen StageRack automatically after a crash", s.enabled);
    addToggle (*this, engineOn, "Reopen with the audio running", s.engineOn,
               "Off: the app always comes back with the audio device closed until you choose Audio > Start Audio.");
    addToggle (*this, notify, "Show a macOS notification when it was reopened", s.notify);
    addToggle (*this, writeLog, "Write every crash to crashes.log", s.writeLog,
               "In the StageRack data folder: time, process, the macOS crash report and what was done.");

    delayLabel.setText ("Wait before reopening", juce::dontSendNotification);
    maxLabel.setText ("Crash loop: after", juce::dontSendNotification);
    windowLabel.setText ("crashes within", juce::dontSendNotification);
    for (auto* l : { &delayLabel, &maxLabel, &windowLabel })
        addAndMakeVisible (*l);

    fillCombo (delay, delays, s.delaySeconds, "s");
    fillCombo (maxCrashes, maxes, s.maxCrashes, "crashes");
    fillCombo (window, windows, s.windowMinutes, "min");
    for (auto* c : { &delay, &maxCrashes, &window })
        addAndMakeVisible (*c);

    addNote (*this, summaryLabel, {});
    addNote (*this, lastLine, {});
    addAndMakeVisible (openLog);

    for (auto* t : { &enabled, &engineOn, &notify, &writeLog })
        t->onClick = [this] { changed(); };
    for (auto* c : { &delay, &maxCrashes, &window })
        c->onChange = [this] { changed(); };

    openLog.onClick = [this]
    {
        const auto f = guardian::crashLogFile (PluginManager::getDataDirectory());
        if (f.existsAsFile()) f.startAsProcess(); else f.getParentDirectory().revealToUser();
    };

    refresh();
}

void CrashRestartPanel::changed()
{
    auto s = guardian::Settings::load (props);
    s.enabled = enabled.getToggleState();
    s.engineOn = engineOn.getToggleState();
    s.notify = notify.getToggleState();
    s.writeLog = writeLog.getToggleState();
    s.delaySeconds = comboValue (delay, delays);
    s.maxCrashes = comboValue (maxCrashes, maxes);
    s.windowMinutes = comboValue (window, windows);
    s.save (props);
    if (OpsHooks::get().settingsChanged)
        OpsHooks::get().settingsChanged();   // new guardian with the new values (if the feature is on)
    refresh();
}

void CrashRestartPanel::refresh()
{
    const auto s = guardian::Settings::load (props);
    summaryLabel.setText (guardian::describe (s), juce::dontSendNotification);

    juce::StringArray lines;
    lines.addLines (guardian::crashLogFile (PluginManager::getDataDirectory()).loadFileAsString());
    lines.removeEmptyStrings();
    lastLine.setText (lines.isEmpty() ? "No crash recorded." : "Last crash: " + lines[lines.size() - 1], juce::dontSendNotification);

    for (auto* c : std::initializer_list<juce::Component*> { &engineOn, &notify, &writeLog, &delay, &maxCrashes, &window })
        c->setEnabled (s.enabled);

    if (getWidth() > 0)
        layoutFor (getWidth());
}

void CrashRestartPanel::visibilityChanged()   { if (isVisible()) refresh(); }

void CrashRestartPanel::lookAndFeelChanged()
{
    title.setColour (juce::Label::textColourId, theme::accent);
    for (auto* l : { &note, &summaryLabel, &lastLine })
        l->setColour (juce::Label::textColourId, theme::textDim);
}

int CrashRestartPanel::layoutFor (int w)
{
    int y = 6;
    auto row = [&] (int h) { auto r = juce::Rectangle<int> (0, y, w, h); y += h + 4; return r; };
    auto text = [&] (juce::Label& l, int indent = 0)
    {
        const int h = textHeight (l, w - indent);
        auto r = juce::Rectangle<int> (indent, y, w - indent, h);
        y += h + 4;
        return r;
    };

    title.setBounds (row (24));
    note.setBounds (text (note));
    y += 4;
    enabled.setBounds (row (26));
    engineOn.setBounds (row (26).withTrimmedLeft (22));
    notify.setBounds (row (26).withTrimmedLeft (22));
    writeLog.setBounds (row (26).withTrimmedLeft (22));
    y += 4;

    auto r = row (28).withTrimmedLeft (22);
    delayLabel.setBounds (r.removeFromLeft (150)); delay.setBounds (r.removeFromLeft (90));
    r = row (28).withTrimmedLeft (22);
    maxLabel.setBounds (r.removeFromLeft (150)); maxCrashes.setBounds (r.removeFromLeft (110)); r.removeFromLeft (8);
    windowLabel.setBounds (r.removeFromLeft (100)); window.setBounds (r.removeFromLeft (90));

    y += 6;
    summaryLabel.setBounds (text (summaryLabel));
    lastLine.setBounds (text (lastLine));
    openLog.setBounds (row (28).removeFromLeft (140));

    setSize (w, y + 8);
    return y + 8;
}

//==============================================================================
ShowModePanel::ShowModePanel (juce::PropertiesFile& p) : props (p)
{
    const auto o = showmode::Options::load (props);

    addHeading (*this, title, "SHOW MODE");
    addNote (*this, note, "One switch for \"this Mac is on stage tonight\" (Audio menu > Show Mode, Cmd+Alt+B). Each line below is "
                          "its own option; nothing is done behind your back, and the Mac password is asked only if you switch on administrator rights below. "
                          "StageRack already keeps App Nap and idle sleep off whenever it runs.");
    addAndMakeVisible (toggle);
    addNote (*this, status, {});

    addToggle (*this, preventSleep, "Prevent the Mac from sleeping", o.preventSleep);
    addNote (*this, sleepNote, "On mains power the Mac stays awake even with the lid closed (external display). On battery macOS may still sleep it.");
    addToggle (*this, keepDisplay, "Keep the display on", o.keepDisplayOn);
    addToggle (*this, timeMachine, "Stop Time Machine backups", o.stopTimeMachine);
    addNote (*this, tmNote, "macOS cannot switch Time Machine off without admin rights: a backup that starts is stopped within 30 seconds.");
    addToggle (*this, spotlight, "Warn when Spotlight is indexing", o.watchSpotlight);
    addNote (*this, spotNote, "To switch indexing off during the show, turn on administrator rights below. Without them it is only watched: the warning appears here while it uses a lot of CPU.");
    addToggle (*this, admin, "Use administrator rights (asks the Mac password)", o.useAdmin,
               "At the start of Show mode: Time Machine automatic backups and Spotlight indexing are really switched off. At the end they come back.");
    addNote (*this, adminNote, "If you cancel a password dialog nothing breaks: they stay as they are, or come back at the end of the next Show mode. Needs an administrator account. "
                               "Time Machine also needs Full Disk Access for StageRack (to be given again after an update).");
    addAndMakeVisible (diskAccess);
    addAndMakeVisible (permission);
    addNote (*this, permissionNote, {});
    addToggle (*this, askTouchId, "Ask for Touch ID to switch Show mode on or off", o.askTouchId);
    addNote (*this, touchNote, "A check that it is you (Touch ID, or the Mac password where there is none). It does not replace the administrator password: the button above does.");
    addToggle (*this, wifi, "Turn Wi-Fi off (asks first)", o.wifiOff,
               "Dante and the stage network are wired: Wi-Fi only adds interference and background traffic.");
    addNote (*this, wifiNote, "Wi-Fi comes back on when Show mode ends (or at the next launch if the app died meanwhile).");
    wifiChoiceLabel.setText ("When Show mode starts:", juce::dontSendNotification);
    wifiChoiceLabel.setFont (theme::font (13.0f));
    addAndMakeVisible (wifiChoiceLabel);
    wifiChoice.addItemList ({ "Ask me", "Turn Wi-Fi off", "Keep Wi-Fi on" }, 1);
    wifiChoice.setSelectedId (o.wifiChoice + 1, juce::dontSendNotification);
    wifiChoice.onChange = [this] { changed(); };
    addAndMakeVisible (wifiChoice);
    addToggle (*this, startWithApp, "Start Show mode every time StageRack opens", o.startWithApp);
    addToggle (*this, reopenAudio, "Reopen the audio interface by itself when it comes back", o.reopenAudio,
               "Dante restarted, USB cable replugged: with this on the audio resumes without a click. Applies with Show mode off too.");
    addNote (*this, reopenNote, "Off: StageRack only says the interface is back; Audio > Start Audio reopens it.");

    addHeading (*this, manualTitle, "BY HAND");
    addNote (*this, manualNote, "macOS has no command for these: the buttons open the right System Settings page.");
    for (auto* b : { &bluetooth, &focus, &spotlightSettings })
        addAndMakeVisible (*b);

    for (auto* t : { &preventSleep, &keepDisplay, &timeMachine, &spotlight, &admin, &askTouchId, &wifi, &startWithApp, &reopenAudio })
        t->onClick = [this] { changed(); };

    diskAccess.onClick = [] { showmode::Controller::openSettingsPage ("disk"); };
    permission.onClick = [this]
    {
        permissionBusy = true;
        permissionError = {};
        refreshPermission();
        const bool install = ! showmode::Controller::permissionInstalled();
        juce::Thread::launch ([safe = juce::Component::SafePointer<ShowModePanel> (this), install]
        {
            const auto error = showmode::Controller::setPermission (install);   // the password dialog
            juce::MessageManager::callAsync ([safe, error]
            {
                if (safe == nullptr)
                    return;
                safe->permissionBusy = false;
                safe->permissionError = error;
                safe->refreshPermission();
            });
        });
    };
    refreshPermission();
    toggle.onClick = [] { if (OpsHooks::get().toggleShowMode) OpsHooks::get().toggleShowMode(); };
    bluetooth.onClick = [] { showmode::Controller::openSettingsPage ("bluetooth"); };
    focus.onClick = [] { showmode::Controller::openSettingsPage ("focus"); };
    spotlightSettings.onClick = [] { showmode::Controller::openSettingsPage ("spotlight"); };

    timerCallback();
}

void ShowModePanel::changed()
{
    showmode::Options o;
    o.preventSleep = preventSleep.getToggleState();
    o.keepDisplayOn = keepDisplay.getToggleState();
    o.stopTimeMachine = timeMachine.getToggleState();
    o.watchSpotlight = spotlight.getToggleState();
    o.wifiOff = wifi.getToggleState();
    o.useAdmin = admin.getToggleState();
    o.askTouchId = askTouchId.getToggleState();
    o.wifiChoice = juce::jmax (0, wifiChoice.getSelectedId() - 1);
    o.startWithApp = startWithApp.getToggleState();
    o.reopenAudio = reopenAudio.getToggleState();
    o.save (props);

    if (OpsHooks::get().settingsChanged)
        OpsHooks::get().settingsChanged();
}

void ShowModePanel::refreshPermission()
{
    const bool installed = showmode::Controller::permissionInstalled();
    permission.setEnabled (! permissionBusy);
    permission.setButtonText (installed ? "Ask for the password again..." : "Don't ask for the password again...");

    juce::String s = installed
        ? "Remembered: Show mode switches Time Machine and Spotlight without asking. To undo, press the button (one password)."
        : "One password now, then never again: macOS gets a rule that lets your user run these four commands only "
          "(tmutil enable / disable, mdutil -a -i on / off). Any program running as you can then use them too.";

    if (permissionError.isNotEmpty())
        s << "\nNot changed: " << permissionError;

    if (s != permissionNote.getText())
    {
        permissionNote.setText (s, juce::dontSendNotification);
        if (getWidth() > 0) layoutFor (getWidth());
        if (auto* p = getParentComponent()) p->childBoundsChanged (this);
    }
}

void ShowModePanel::visibilityChanged()
{
    if (isVisible()) startTimerHz (2); else stopTimer();
}

void ShowModePanel::timerCallback()
{
    if (! wifiChoice.isPopupActive())
        wifiChoice.setSelectedId (showmode::Options::load (props).wifiChoice + 1, juce::dontSendNotification);

    auto& c = showmode::Controller::get();
    juce::String s;

    if (c.isActive())
    {
        s = "SHOW MODE IS ON";
        for (auto& l : c.summary()) s << "\n  \xe2\x80\xa2 " << l;
        for (auto& l : c.warnings()) s << "\n  ! " << l;
    }
    else
        s = "Show mode is off.";

    toggle.setButtonText (c.isActive() ? "END SHOW MODE" : "START SHOW MODE");

    if (s != shownStatus)
    {
        shownStatus = s;
        status.setText (s, juce::dontSendNotification);
        status.setColour (juce::Label::textColourId, c.isActive() ? (c.warnings().isEmpty() ? theme::accent : theme::amber) : theme::textDim);
        if (getWidth() > 0) layoutFor (getWidth());
        if (auto* p = getParentComponent()) p->childBoundsChanged (this);
    }
}

void ShowModePanel::lookAndFeelChanged()
{
    title.setColour (juce::Label::textColourId, theme::accent);
    manualTitle.setColour (juce::Label::textColourId, theme::accent);
    for (auto* l : { &note, &sleepNote, &tmNote, &spotNote, &adminNote, &permissionNote, &touchNote, &wifiNote, &reopenNote, &manualNote })
        l->setColour (juce::Label::textColourId, theme::textDim);
}

int ShowModePanel::layoutFor (int w)
{
    int y = 6;
    auto row = [&] (int h) { auto r = juce::Rectangle<int> (0, y, w, h); y += h + 4; return r; };
    auto text = [&] (juce::Label& l, int indent = 0)
    {
        const int h = textHeight (l, w - indent);
        auto r = juce::Rectangle<int> (indent, y, w - indent, h);
        y += h + 4;
        return r;
    };

    title.setBounds (row (24));
    note.setBounds (text (note));
    y += 4;
    toggle.setBounds (row (30).removeFromLeft (180));
    status.setBounds (text (status));
    y += 6;

    preventSleep.setBounds (row (26));
    sleepNote.setBounds (text (sleepNote, 26));
    keepDisplay.setBounds (row (26));
    timeMachine.setBounds (row (26));
    tmNote.setBounds (text (tmNote, 26));
    spotlight.setBounds (row (26));
    spotNote.setBounds (text (spotNote, 26));
    admin.setBounds (row (26));
    adminNote.setBounds (text (adminNote, 26));
    auto buttons = row (28).withTrimmedLeft (26);
    permission.setBounds (buttons.removeFromLeft (290)); buttons.removeFromLeft (8);
    diskAccess.setBounds (buttons.removeFromLeft (180));
    permissionNote.setBounds (text (permissionNote, 26));
    askTouchId.setBounds (row (26));
    touchNote.setBounds (text (touchNote, 26));
    wifi.setBounds (row (26));
    auto choice = row (26).withTrimmedLeft (26);
    wifiChoiceLabel.setBounds (choice.removeFromLeft (170));
    wifiChoice.setBounds (choice.removeFromLeft (170));
    wifiNote.setBounds (text (wifiNote, 26));
    startWithApp.setBounds (row (26));
    y += 6;
    reopenAudio.setBounds (row (26));
    reopenNote.setBounds (text (reopenNote, 26));
    y += 8;

    manualTitle.setBounds (row (24));
    manualNote.setBounds (text (manualNote));
    auto r = row (28);
    bluetooth.setBounds (r.removeFromLeft (150)); r.removeFromLeft (8);
    focus.setBounds (r.removeFromLeft (170)); r.removeFromLeft (8);
    spotlightSettings.setBounds (r.removeFromLeft (150));

    setSize (w, y + 8);
    return y + 8;
}

} // namespace stagerack
