#include "MainComponent.h"
#include "../Plugins/Sandbox/IsolationPolicy.h"
#include "RackViewMenu.h"
#include "TopBar.h"
#include "SceneListComponent.h"
#include "RackComponent.h"
#include "PluginWindow.h"
#include "RackWindow.h"
#include "PluginManagerWindow.h"
#include "AutomixerWindow.h"
#include "TempoWindow.h"
#include "EditGroupsWindow.h"
#include "MidiMapOverlay.h"
#include "MidiWindow.h"
#include "../Update/Updater.h"
#include "../Update/Changelog.h"
#include "ChangelogWindow.h"
#include "LogExport.h"
#include "ProblemReport.h"
#include "../Engine/CoreAudioProbe.h"
#include "../Engine/Guardian.h"
#include "../Engine/ShowMode.h"
#include "OpsSettings.h"
#include <thread>
#include <cstdio>

namespace stagerack
{

MainComponent::MainComponent()
{
    auto& settings = pluginManager.getSettings();
    theme::setLight (settings.getBoolValue ("lightTheme", false));
    theme::tintRacks = settings.getBoolValue ("tintRacks", true);
    SendsPanel::knobStyle = settings.getIntValue ("sendStyle", 0) == 0;
    SendsPanel::onStyleChanged = [this] { sendStyleChanged(); };
    theme::tapFlash = juce::jlimit (0, 4, settings.getIntValue ("tapFlash", 2));
    Rack::defaultViewMode = juce::jlimit (0, 2, settings.getIntValue ("pluginView", 1));   // new plugins: mini view
    Session::outputsFollowInputs = settings.getBoolValue ("outFollowsIn", true);
    features::load (settings);   // SETTINGS > Features: macro functions the user switched off
    sandbox::IsolationPolicy::load (settings);   // SETTINGS > Performance > Plugin isolation
    lnf.applyColours();
    juce::LookAndFeel::setDefaultLookAndFeel (&lnf);

    engine.nextSceneCC = settings.getIntValue ("nextSceneCC", 80);
    engine.prevSceneCC = settings.getIntValue ("prevSceneCC", 81);
    engine.osc.setEnabled (settings.getBoolValue ("oscIn", false) && features::has (features::tempo),   // OSC drives the tempos
                           settings.getIntValue ("oscPort", OscInput::defaultPort));
    engine.hopAlignEnabled = settings.getBoolValue ("hopAlign", true);
    engine.forceParallel = settings.getBoolValue ("forceMulticore", false);   // SETTINGS -> Performance
    engine.logWatch = std::getenv ("STAGERACK_WATCHLOG") != nullptr;   // diagnostics: print the hop watch decisions
    if (engine.logWatch) std::setvbuf (stdout, nullptr, _IOLBF, 0);
    engine.setWakeAssistMode (settings.getIntValue ("wakeAssist", 0));

    if (settings.containsKey ("workers"))
        engine.presetWorkerThreads (settings.getIntValue ("workers", -1));

    // MIDI remote: the MIDI thread asks it first (a mapped control is not a scene change / tap)
    engine.midiRemote = [this] (const juce::String& id, const juce::String& name, const juce::MidiMessage& m)
    {
        auto* mc = midiForCallback.load();
        return mc != nullptr && mc->handleMidi (id, name, m);
    };

    // The first CoreAudio call blocks until coreaudiod answers. If coreaudiod is stuck (a HAL
    // driver spinning it), opening the device here would hang the app before any window shows:
    // ask CoreAudio from a background thread and open the device only once it has answered.
    audioReady = coreaudio::waitUntilReady (1500);

    if (audioReady)
        startAudioDevice();

    session = std::make_unique<Session> (engine, pluginManager);

    // Racks added or duplicated while the callback already uses most of its period would push every
    // rack into dropouts (seen 2026-12-15: ~40 De-Feedback copies at 16 samples, hundreds of LATE a second).
    // Better a "no" than the drops: the projected load (average load grown by the new racks) must stay
    // under 50% of the period. Tests and CLI tools do not go through here; STAGERACK_NO_ADD_GUARD=1 turns it off.
    if (juce::SystemStats::getEnvironmentVariable ("STAGERACK_NO_ADD_GUARD", {}).isEmpty())
        session->addGuard = [this] (int count)
        {
            const int racks = engine.getNumRacks();
            // the peak (a De-Feedback hop every 4 ms is what goes over, not the average) and, if the
            // advisor already hears real overload, no new rack at all
            const double load = juce::jmax (engine.getAverageLoad(), engine.getCallbackLoad());
            const double projected = load * (double) (racks + count) / (double) juce::jmax (1, racks);

            if (std::getenv ("STAGERACK_GUARD_DEBUG") != nullptr)
                std::fprintf (stderr, "add-guard: racks %d +%d avg %.2f peak %.2f projected %.2f advisor %d\n", racks, count,
                              engine.getAverageLoad(), engine.getCallbackLoad(), projected, (int) engine.budget.isActive());

            if (racks < 2 || (! engine.budget.isActive() && (load < 0.10 || projected <= 0.5)))
                return true;

            if (! addGuardShown)
            {
                addGuardShown = true;
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "CPU nearly full",
                    "The audio engine already uses " + juce::String (juce::roundToInt (load * 100.0))
                      + "% of the buffer time with " + juce::String (racks) + " racks: adding "
                      + juce::String (count) + " more would make the audio drop.\n\n"
                        "Use a bigger buffer, or remove or bypass something first.",
                    "OK", this, juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<MainComponent> (this)] (int)
                                                                      { if (safe != nullptr) safe->addGuardShown = false; }));
            }
            return false;
        };
    session->onPluginAboutToBeDeleted = [] (juce::AudioPluginInstance* p) { PluginWindow::closeFor (p); };
    session->onRackAboutToBeRemoved = [this] (Rack& r)
    {
        for (auto* rc : rackComponents)
            if (&rc->getRack() == &r)
                rc->markRackGone();
    };
    session->onPluginReplaced = [] (juce::AudioPluginInstance* o, juce::AudioPluginInstance* n) { PluginWindow::replace (o, n); };
    PluginWindow::setSession (session.get());   // the bar of the plugin windows (tempo, sidechain)
    PluginWindow::closeOthers = settings.getBoolValue ("pluginWindowsCloseOthers", true);
    session->addChangeListener (this);
    session->captureAppSettings = [this] { return captureAppSettings(); };
    session->applyAppSettings = [safe = juce::Component::SafePointer<MainComponent> (this)] (const juce::ValueTree& t)
    {
        // after the load has finished (racks get rebuilt when features change)
        juce::MessageManager::callAsync ([safe, t = t.createCopy()] { if (safe != nullptr) safe->applyAppSettings (t); });
    };

    edit = std::make_unique<EditController> (*session);
    edit->onRackSizeChanged = [this] (int) { layoutRacks(); };
    edit->onUserAction = [this] { grabKeyboardFocus(); };
    edit->addChangeListener (this);

    midi = std::make_unique<MidiControl> (*session);
    if (auto xml = settings.getXmlValue ("midiControllers"))
        midi->controllersFromTree (juce::ValueTree::fromXml (*xml));
    if (auto xml = settings.getXmlValue ("midiDefaultMap"))
        midi->defaultMap = juce::ValueTree::fromXml (*xml);
    midi->selectedRack = [this]() -> Rack*
    {
        const auto ids = edit != nullptr ? edit->targetRacks() : juce::Array<int>();
        return ids.isEmpty() ? nullptr : engine.findRack (ids.getFirst());
    };
    midi->linkedRacks = [this] (Rack& r)
    {
        std::vector<Rack*> v;
        if (edit != nullptr)
            for (auto* o : edit->linkedRacks (r, {}, EditController::Link::mix))   // its active edit group
                v.push_back (o);
        return v;
    };
    midi->onSettingsChanged = [this] { saveMidiSettings(); };
    midi->onChange = [this]
    {
        if (midiOverlay != nullptr && midiOverlay->isVisible() != midi->isMapMode())
            setMidiMapMode (midi->isMapMode());
    };
    midiForCallback = midi.get();

    topBar = std::make_unique<TopBar> (*session);
    topBar->onNew      = [this] { newSession(); };
    topBar->onOpen     = [this] { openSession(); };
    topBar->onSave     = [this] { saveSession (false); };
    topBar->onPlugins  = [this] { openPluginManager(); };
    topBar->onSettings = [this] { openSettings(); };
    topBar->onToggleLayout = [this] { setVerticalLayout (! verticalLayout); };
    topBar->onAutomixView = [this] { openAutomixer(); };
    topBar->onTempoView = [this] { openTempo(); };
    topBar->onGroupsView = [this] { openEditGroups(); };
    topBar->onMidiMap = [this] { setMidiMapMode (! midi->isMapMode()); };
    topBar->onMidiWindow = [this] { openMidiWindow(); };
    tapKeys = std::make_unique<TapKeys>();
    // the tap keys also work while a plugin editor has the keyboard (the editor would get them)
    installKeyMonitor ([safe = juce::Component::SafePointer<MainComponent> (this)] (void* view, int key, bool repeat, bool mods, bool typing)
    {
        if (safe == nullptr || mods || typing || ! features::has (features::tempo) || ! safe->engine.tempo.isKeyUsed (key))
            return false;

        bool inPluginWindow = false;
        for (int i = juce::ComponentPeer::getNumPeers(); --i >= 0;)
            if (auto* peer = juce::ComponentPeer::getPeer (i); peer != nullptr && peer->getNativeHandle() == view)
                inPluginWindow = dynamic_cast<PluginWindow*> (&peer->getComponent()) != nullptr;

        if (! inPluginWindow)
            return false;   // our own windows handle their keys

        if (! repeat)
            safe->engine.tempo.handleKey (key, TempoEngine::nowSec());
        return true;
    });
    topBar->onToggleTheme = [this] { toggleLightTheme(); };
    topBar->onShowMode = [this] { showModeFromTopBar(); };
    topBar->deviceStatus = [this] { return deviceGuard != nullptr ? deviceGuard->getStatus() : juce::String(); };
    topBar->onDeviceClicked = [this] { openSettings (0); };   // the device info: audio device settings
    topBar->onLiveClicked = [this] { setLiveMode (! liveModeOn); };
    topBar->setLayoutString (settings.getValue ("topBarLayout", TopBar::defaultLayoutString()));
    topBar->onLayoutChanged = [this] (const juce::String& l) { pluginManager.getSettings().setValue ("topBarLayout", l); };
    addAndMakeVisible (*topBar);

    sceneList = std::make_unique<SceneListComponent> (*session);
    addAndMakeVisible (*sceneList);

    scenesToggle.onClick = [this] { setScenesCollapsed (! scenesCollapsed); };
    addAndMakeVisible (scenesToggle);

    rackViewport.setViewedComponent (&rackContainer, false);
    rackViewport.setScrollBarsShown (true, false);
    rackViewport.setScrollBarThickness (8);
    addAndMakeVisible (rackViewport);
    rackViewport.addMouseListener (this, true);   // clicks on the empty space around the racks

    lookAndFeelChanged();
    addRackButton.setButtonText ("+  ADD RACK");
    addRackButton.setTooltip ("Add a rack (Cmd+R). Right-click: add several racks at once, on consecutive inputs");
    addRackButton.onClick = [this] { session->addRack(); };
    addRackButton.onRightClick = [this] { showAddRacksMenu(); };
    rackContainer.addAndMakeVisible (addRackButton);

    RackWindow::openRequest = [this] (int rackId, int slot) { openRackWindow (rackId, slot); };
    rackView = std::make_unique<RackView> (*session, *edit, pluginManager.getSettings());
    rackView->onOverview = [this] { showOverview(); };
    rackView->onNeedsSpace = [this] (int dx, int dy)
    {
        if (secondScreen && rackWindow != nullptr && rackWindow->isVisible())
            rackWindow->grow (dx, dy);
    };
    addChildComponent (*rackView);

    midiOverlay = std::make_unique<MidiMapOverlay> (*this, *session, *midi);
    midiOverlay->onOpenWindow = [this] { openMidiWindow(); };
    midiOverlay->onDone = [this] { setMidiMapMode (false); };
    addChildComponent (*midiOverlay);

    autosave = std::make_unique<Autosave> (*session);
    dropoutLog = std::make_unique<DropoutLog> (engine, PluginManager::getDataDirectory().getChildFile ("dropouts.log"));
    systemhealth::beginLiveActivity();   // no App Nap, no idle sleep, precise timers while we run
    systemhealth::memoryPressure();      // starts listening
    systemhealth::requestMicAccess();    // never asked: the system prompt now, not silent inputs later
    commonConstructorTail();

    if (audioReady)
        midi->openDevices();
}

void MainComponent::saveMidiSettings()
{
    auto& settings = pluginManager.getSettings();
    if (auto xml = midi->controllersToTree().createXml())
        settings.setValue ("midiControllers", xml.get());
    if (midi->defaultMap.isValid())
    {
        if (auto xml = midi->defaultMap.createXml())
            settings.setValue ("midiDefaultMap", xml.get());
    }
    else
        settings.removeValue ("midiDefaultMap");
}

void MainComponent::setMidiMapMode (bool on)
{
    if (midi->isMapMode() != on)
        midi->setMapMode (on);   // calls back here through onChange

    midiOverlay->setBounds (getLocalBounds());
    midiOverlay->setVisible (on);
    midiOverlay->setActive (on);
    if (on) midiOverlay->toFront (true);
    else    grabKeyboardFocus();
    topBar->updateMeters();
    commands.commandStatusChanged();
}

void MainComponent::openMidiWindow()
{
    if (midiWindow == nullptr)
    {
        midiWindow = std::make_unique<MidiWindow> (*session, *midi);
        midiWindow->getPanel().onToggleMapMode = [this] { setMidiMapMode (! midi->isMapMode()); };
        midiWindow->getPanel().onDefaultMapChanged = [this] { saveMidiSettings(); };
    }
    midiWindow->setVisible (true);
    midiWindow->toFront (true);
}

void MainComponent::openPluginManager()
{
    if (pluginWindow == nullptr)
        pluginWindow = std::make_unique<PluginManagerWindow> (pluginManager);
    pluginWindow->setVisible (true);
    pluginWindow->toFront (true);
}

void MainComponent::openEditGroups()
{
    if (editGroupsWindow == nullptr)
    {
        editGroupsWindow = std::make_unique<EditGroupsWindow> (*session, *edit);
        editGroupsWindow->getPanel().onChanged = [this]
        {
            for (auto* rc : rackComponents)
            {
                rc->resized();   // group badge in / out
                rc->repaint();
            }
            layoutRacks();
            topBar->updateMeters();
            commands.commandStatusChanged();
        };
    }

    editGroupsWindow->setVisible (true);
    editGroupsWindow->toFront (true);
}

void MainComponent::openTempo()
{
    if (tempoWindow == nullptr)
        tempoWindow = std::make_unique<TempoWindow> (*session);
    tempoWindow->setVisible (true);
    tempoWindow->toFront (true);
}

void MainComponent::openAutomixer()
{
    if (automixerWindow == nullptr)
        automixerWindow = std::make_unique<AutomixerWindow> (*session);
    automixerWindow->setVisible (true);
    automixerWindow->toFront (true);
}

/** SETTINGS > Features changed: what is off disappears everywhere and stops acting. */
void MainComponent::startOps()
{
    auto& settings = pluginManager.getSettings();
    const auto dataDir = PluginManager::getDataDirectory();
    guardian::Link::get().allowArming();   // only the real app window arms the crash guardian

    // Reopened by the guardian in the middle of a show: Show mode goes on (the power assertions died with
    // the old process, Wi-Fi stays off). Any other start: undo what a Show mode that never ended left behind.
    const bool resumeShow = guardian::wasRestarted() && features::has (features::showMode) && showmode::Controller::wasActiveBeforeCrash (dataDir);
    if (! resumeShow)
        showmode::Controller::restoreLeftovers (dataDir);

    OpsHooks::get().toggleShowMode = [safe = juce::Component::SafePointer<MainComponent> (this)] { if (safe != nullptr) safe->toggleShowMode(); };
    OpsHooks::get().settingsChanged = [safe = juce::Component::SafePointer<MainComponent> (this)] { if (safe != nullptr) safe->applyOpsSettings(); };
    applyOpsSettings();

    const auto show = showmode::Options::load (settings);
    if (features::has (features::showMode) && (show.startWithApp || resumeShow))
        showmode::Controller::get().activate (show, show.wifiOff && show.wifiChoice == 1, dataDir, resumeShow);   // Wi-Fi off only if that answer was remembered
}

void MainComponent::applyOpsSettings()
{
    auto& settings = pluginManager.getSettings();
    auto g = guardian::Settings::load (settings);
    g.enabled = g.enabled && features::has (features::autoRestart);
    guardian::Link::get().configure (g, PluginManager::getDataDirectory());

    if (deviceGuard != nullptr)
        deviceGuard->setAutoReopen (showmode::Options::load (settings).reopenAudio);
}

void MainComponent::toggleShowMode()
{
    auto& c = showmode::Controller::get();

    if (! features::has (features::showMode))
        return;

    const bool on = ! c.isActive();

    if (! showmode::Options::load (pluginManager.getSettings()).askTouchId)
    {
        switchShowMode (on);
        return;
    }

    if (showModeConfirming)
        return;

    showModeConfirming = true;
    showmode::Controller::confirmUser (on ? "switch Show mode on" : "switch Show mode off",
                                       [safe = juce::Component::SafePointer<MainComponent> (this), on] (bool ok)
    {
        if (safe == nullptr)
            return;

        safe->showModeConfirming = false;

        if (ok && showmode::Controller::get().isActive() != on)
            safe->switchShowMode (on);
    });
}

void MainComponent::showModeFromTopBar()
{
    // one tap in the middle of a show must not bring back Wi-Fi and Spotlight: ending it asks (Touch ID does that already)
    if (! showmode::Controller::get().isActive() || showmode::Options::load (pluginManager.getSettings()).askTouchId)
    {
        toggleShowMode();
        return;
    }

    auto options = juce::MessageBoxOptions()
        .withIconType (juce::MessageBoxIconType::QuestionIcon)
        .withTitle ("End Show mode?")
        .withMessage ("Sleep, Time Machine, Spotlight and Wi-Fi go back to normal.")
        .withButton ("End Show mode", 1)
        .withButton ("Cancel", 0)
        .withAssociatedComponent (this);
    juce::AlertWindow::showAsync (options, juce::ModalCallbackFunction::create (
        [safe = juce::Component::SafePointer<MainComponent> (this)] (int result)
        {
            if (result == 1 && safe != nullptr && showmode::Controller::get().isActive())
                safe->toggleShowMode();
        }));
}

void MainComponent::switchShowMode (bool on)
{
    auto& c = showmode::Controller::get();

    if (! features::has (features::showMode))
        return;

    if (! on)
    {
        c.deactivate();
        appMenu.menuItemsChanged();
        return;
    }

    const auto o = showmode::Options::load (pluginManager.getSettings());
    auto go = [safe = juce::Component::SafePointer<MainComponent> (this), o] (bool wifiOk)
    {
        showmode::Controller::get().activate (o, wifiOk, PluginManager::getDataDirectory());
        if (safe != nullptr) safe->appMenu.menuItemsChanged();
    };

    if (o.wifiOff && o.wifiChoice == 0 && showmode::Controller::wifiDevice().isNotEmpty())
    {
        auto* window = new juce::AlertWindow ("Show mode: turn Wi-Fi off?",
                                              "Wi-Fi is switched off while Show mode lasts and back on when it ends (or at the next launch if StageRack closes before).\n\n"
                                              "Wired networks (Dante, Ethernet) are not affected.",
                                              juce::MessageBoxIconType::QuestionIcon, this);
        auto remember = std::make_shared<juce::ToggleButton> ("Remember my choice");
        remember->setSize (260, 24);
        remember->setName ({});   // AlertWindow would draw the name as a second label
        window->addCustomComponent (remember.get());
        window->addButton ("Turn Wi-Fi off", 1);
        window->addButton ("Keep Wi-Fi on", 2);
        window->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        window->enterModalState (true, juce::ModalCallbackFunction::create (
            [safe = juce::Component::SafePointer<MainComponent> (this), go, remember] (int result)
            {
                if (result == 0)
                    return;

                if (safe != nullptr && remember->getToggleState())
                    safe->pluginManager.getSettings().setValue ("show_wifiChoice", result);   // SETTINGS > Show mode changes it back

                go (result == 1);
            }), true);
        return;
    }

    go (o.wifiOff && o.wifiChoice == 1);
}

void MainComponent::featuresChanged()
{
    features::save (pluginManager.getSettings());

    if (! features::has (features::showMode))
        showmode::Controller::get().deactivate();

    applyOpsSettings();   // the guardian follows its feature switch

    if (! features::has (features::midi) && midi->isMapMode())
        setMidiMapMode (false);
    if (! features::has (features::midi))      midiWindow = nullptr;
    if (! features::has (features::automix))   automixerWindow = nullptr;
    if (! features::has (features::tempo))     tempoWindow = nullptr;
    if (! features::has (features::editGroups)) editGroupsWindow = nullptr;

    // Live view off: windows closed, embedded editor given back, per-plugin meters off, slots open
    // the normal plugin window again (the LIVE setting is kept for when it comes back)
    RackWindow::liveMode = liveModeOn && features::has (features::liveView);

    if (! features::has (features::liveView))
    {
        if (rackPageShown)
            showRackPage (false);

        if (rackWindow != nullptr)
        {
            rackWindow->closeButtonPressed();
            rackWindow = nullptr;
        }

        if (rackView != nullptr)
            rackView->releaseEditor();
    }

    engine.setRoutingEnabled (engine.isRoutingEnabled());   // buses on / off: graph again
    {
        auto& settings = pluginManager.getSettings();
        engine.osc.setEnabled (settings.getBoolValue ("oscIn", false) && features::has (features::tempo),
                               settings.getIntValue ("oscPort", OscInput::defaultPort));
    }

    topBar->featuresChanged();
    rackComponents.clear();   // rebuilt with what they may show now
    syncRacks();
    resized();
    appMenu.menuItemsChanged();
    commands.commandStatusChanged();
}

//==============================================================================
// App settings saved in the session: what a session needs to come back
// as it was: features, audio device, top bar, sends, look. SETTINGS → Features → "Sessions
// remember app settings" (setting `sessionAppSettings`, default on) turns the recall off.
juce::ValueTree MainComponent::captureAppSettings()
{
    auto& settings = pluginManager.getSettings();
    juce::ValueTree t ("APPSETTINGS");

    for (int f = 0; f < features::numFeatures; ++f)
        if (features::perSession ((features::Feature) f))
            t.setProperty (juce::String ("feature_") + features::key ((features::Feature) f), features::has ((features::Feature) f), nullptr);

    t.setProperty ("topBarLayout", topBar != nullptr ? topBar->getLayoutString() : settings.getValue ("topBarLayout"), nullptr)
     .setProperty ("sendStyle", SendsPanel::knobStyle ? 0 : 1, nullptr)
     .setProperty ("lightTheme", theme::light, nullptr)
     .setProperty ("tintRacks", theme::tintRacks, nullptr)
     .setProperty ("verticalLayout", verticalLayout, nullptr)
     .setProperty ("tapFlash", theme::tapFlash, nullptr)
     .setProperty ("pluginView", Rack::defaultViewMode, nullptr)
     .setProperty ("outFollowsIn", Session::outputsFollowInputs, nullptr)
     .setProperty ("oscIn", settings.getBoolValue ("oscIn", false), nullptr)
     .setProperty ("oscPort", settings.getIntValue ("oscPort", OscInput::defaultPort), nullptr);

    std::unique_ptr<juce::XmlElement> device;
    if (deviceGuard != nullptr && deviceGuard->getPreferredState() != nullptr)
        device = std::make_unique<juce::XmlElement> (*deviceGuard->getPreferredState());
    else
        device = settings.getXmlValue ("audioDevice");

    if (device != nullptr)
        t.appendChild (juce::ValueTree::fromXml (*device), nullptr);

    return t;
}

void MainComponent::applyAppSettings (const juce::ValueTree& t)
{
    auto& settings = pluginManager.getSettings();

    if (! settings.getBoolValue ("sessionAppSettings", true))
        return;

    juce::StringArray notes;

    // features
    bool featuresDiffer = false;
    for (int f = 0; f < features::numFeatures; ++f)
    {
        const auto key = juce::String ("feature_") + features::key ((features::Feature) f);
        if (features::perSession ((features::Feature) f) && t.hasProperty (key) && (bool) t[key] != features::has ((features::Feature) f))
        {
            features::enabled[f] = (bool) t[key];
            featuresDiffer = true;
        }
    }

    // top bar, sends, look
    if (t.hasProperty ("topBarLayout") && t["topBarLayout"].toString() != topBar->getLayoutString())
    {
        topBar->setLayoutString (t["topBarLayout"].toString());
        settings.setValue ("topBarLayout", topBar->getLayoutString());
        topBar->itemsChanged();
    }

    if (t.hasProperty ("tapFlash"))
    {
        theme::tapFlash = juce::jlimit (0, 4, (int) t["tapFlash"]);
        settings.setValue ("tapFlash", theme::tapFlash);
    }

    if (t.hasProperty ("tintRacks") && (bool) t["tintRacks"] != theme::tintRacks)
    {
        theme::tintRacks = (bool) t["tintRacks"];
        settings.setValue ("tintRacks", theme::tintRacks);
        repaint();
        for (auto* c : getChildren()) c->repaint();
    }

    if (t.hasProperty ("lightTheme") && (bool) t["lightTheme"] != theme::light)
        toggleLightTheme();

    if (t.hasProperty ("verticalLayout") && (bool) t["verticalLayout"] != verticalLayout)
        setVerticalLayout ((bool) t["verticalLayout"]);

    if (t.hasProperty ("oscIn"))
    {
        settings.setValue ("oscIn", (bool) t["oscIn"]);
        settings.setValue ("oscPort", (int) t.getProperty ("oscPort", OscInput::defaultPort));
        if (! featuresDiffer)   // featuresChanged() sets OSC too
            engine.osc.setEnabled ((bool) t["oscIn"] && features::has (features::tempo), settings.getIntValue ("oscPort", OscInput::defaultPort));
    }

    if (featuresDiffer)
        featuresChanged();

    if (t.hasProperty ("pluginView"))
    {
        Rack::defaultViewMode = juce::jlimit (0, 2, (int) t["pluginView"]);
        settings.setValue ("pluginView", Rack::defaultViewMode);
    }
    if (t.hasProperty ("outFollowsIn"))
    {
        Session::outputsFollowInputs = (bool) t["outFollowsIn"];
        settings.setValue ("outFollowsIn", Session::outputsFollowInputs);
    }

    if (t.hasProperty ("sendStyle") && ((int) t["sendStyle"] == 0) != SendsPanel::knobStyle)
    {
        SendsPanel::knobStyle = (int) t["sendStyle"] == 0;
        sendStyleChanged();
    }

    // audio device: only if it is connected here (else the one in use stays, and we say so)
    if (auto dev = t.getChildWithName ("DEVICESETUP"); dev.isValid())
    {
        if (auto xml = dev.createXml())
        {
            if (deviceGuard != nullptr)
            {
                // a session brings its own buffer and rate: say so when they change what runs now
                // (seen 2026-11-26: an older session put a live rig from 32 back to 16 samples)
                juce::StringArray changes;

                if (auto* cur = engine.getDeviceManager().getCurrentAudioDevice())
                {
                    const int newBs = xml->getIntAttribute ("audioDeviceBufferSize", cur->getCurrentBufferSizeSamples());
                    const double newSr = xml->getDoubleAttribute ("audioDeviceRate", cur->getCurrentSampleRate());

                    if (newBs != cur->getCurrentBufferSizeSamples())
                        changes.add ("This session sets the buffer to " + juce::String (newBs) + " samples (it was "
                                   + juce::String (cur->getCurrentBufferSizeSamples()) + "). Change it in the audio device settings and save the session to keep it.");
                    if (std::abs (newSr - cur->getCurrentSampleRate()) > 1.0)
                        changes.add ("This session sets the sample rate to " + juce::String (newSr / 1000.0, 1) + " kHz (it was "
                                   + juce::String (cur->getCurrentSampleRate() / 1000.0, 1) + " kHz).");
                }

                if (! deviceGuard->requestDevice (*xml))
                    notes.add ("The session's audio device (" + xml->getStringAttribute ("audioOutputDeviceName",
                                   xml->getStringAttribute ("audioInputDeviceName")) + ") is not connected: keeping the current one.");
                else
                    notes.addArray (changes);
            }
            else
            {
                settings.setValue ("audioDevice", xml.get());   // CoreAudio not ready yet: the guard reads it when it starts
            }
        }
    }

    if (! notes.isEmpty())
        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "StageRack", notes.joinIntoString ("\n"), {}, this);
}

void MainComponent::repaintEverything()
{
    std::function<void (juce::Component&)> all = [&all] (juce::Component& c)
    {
        c.repaint();
        for (auto* child : c.getChildren())
            all (*child);
    };
    all (*this);
    appMenu.menuItemsChanged();
    commands.commandStatusChanged();
}

void MainComponent::sendStyleChanged()
{
    pluginManager.getSettings().setValue ("sendStyle", SendsPanel::knobStyle ? 0 : 1);
    for (auto* rc : rackComponents)
    {
        rc->resized();
        rc->repaint();
    }
    appMenu.menuItemsChanged();
    commands.commandStatusChanged();
}

void MainComponent::mouseDown (const juce::MouseEvent& e)
{
    // a click on empty space (not on a rack, a slot or a control) drops the selection
    auto* c = e.eventComponent;
    const bool empty = c == this || c == &rackViewport || c == &rackContainer
                    || c == rackContainer.getParentComponent();   // the viewport's content holder

    if (empty && ! e.mods.isPopupMenu())
        edit->clearSelection();
}

void MainComponent::toggleLightTheme()
{
    pluginManager.getSettings().setValue ("lightTheme", ! theme::light);
    setLightTheme (! theme::light);
}

void MainComponent::showAddRacksMenu()
{
    // inputs continue after the highest one in use
    int nextIn = 0;
    for (int i = 0; i < engine.getNumRacks(); ++i)
        if (auto& r = engine.getRack (i); r.inputRackId.load() < 0 && r.inputChannel.load() >= 0)
            nextIn = juce::jmax (nextIn, r.inputChannel.load() + (r.stereoInput.load() ? 2 : 1));

    juce::PopupMenu m;
    m.addSectionHeader ("Add racks on consecutive inputs, from IN " + juce::String (nextIn + 1));

    for (bool stereo : { false, true })
    {
        juce::PopupMenu sub;
        for (int n : { 2, 4, 6, 8, 12, 16, 24, 32 })
        {
            const auto last = nextIn + n * (stereo ? 2 : 1);
            sub.addItem (juce::String (n) + " racks  (IN " + juce::String (nextIn + 1) + "-" + juce::String (last) + ")",
                         [safe = juce::Component::SafePointer<MainComponent> (this), n, stereo]
                         { if (safe != nullptr) safe->session->addRacks (n, stereo); });
        }
        m.addSubMenu (stereo ? "Stereo racks" : "Mono racks", sub);
    }

    m.addSeparator();
    if (features::has (features::routing))   // SETTINGS > Features: buses and sends switched off = no buses offered
        m.addItem ("Add Bus (FX return, sub-group, master bus)", engine.firstFreeBus() > 0, false,
                   [safe = juce::Component::SafePointer<MainComponent> (this)] { if (safe != nullptr) safe->session->addBus(); });
    m.addItem ("Other number...", [safe = juce::Component::SafePointer<MainComponent> (this)]
    {
        if (safe == nullptr)
            return;

        auto* w = new juce::AlertWindow ("Add racks", "How many racks? They take consecutive inputs.", juce::MessageBoxIconType::NoIcon, safe.getComponent());
        w->addTextEditor ("n", "8", "Racks");
        w->addComboBox ("type", { "Mono inputs", "Stereo inputs" });
        w->addButton ("Add", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w] (int result)
        {
            const auto n = juce::jlimit (0, 128, w->getTextEditorContents ("n").getIntValue());
            const bool stereo = w->getComboBoxComponent ("type")->getSelectedItemIndex() == 1;

            if (result == 1 && n > 0 && safe != nullptr)
                safe->session->addRacks (n, stereo);
        }), true);
    });

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&addRackButton));
}

void MainComponent::openSettings (int page)
{
    {
        if (! audioReady)
        {
            // the device list would block on coreaudiod too
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "CoreAudio is not responding",
                "coreaudiod has not answered yet, so the audio settings cannot be opened.\n"
                "If it lasts, a newly installed audio driver may be stuck: remove it or restart coreaudiod "
                "(sudo killall coreaudiod in Terminal).");
            return;
        }

        if (settingsWindow == nullptr)
            settingsWindow = std::make_unique<SettingsWindow> (engine, pluginManager, *session, [this] (bool light) { setLightTheme (light); },
                                                               [this] { updater->checkNow(); });
        settingsWindow->onFeaturesChanged = [this] { featuresChanged(); };
        settingsWindow->onCustomizeTopBar = [this] { topBar->showCustomizeWindow(); };
        settingsWindow->setCommands (&commands);
        if (page >= 0)
            settingsWindow->showPage (page);
        settingsWindow->setVisible (true);
        settingsWindow->toFront (true);
    }
}

void MainComponent::commonConstructorTail()
{
    auto& settings = pluginManager.getSettings();

    if (audioReady)
    {
        loadStartupSession();
    }
    else
    {
        // plugins are prepared when the device starts: wait for CoreAudio before loading them
        session->newSession();
        waitingGeneration = session->getDocumentGeneration();
        addAndMakeVisible (coreAudioWaitLabel);
        coreAudioWaitLabel.setJustificationType (juce::Justification::centred);
        coreAudioWaitLabel.setFont (theme::font (15.0f, true));
        coreAudioWaitLabel.setColour (juce::Label::textColourId, theme::amber);
        coreAudioWaitLabel.setText ("Waiting for CoreAudio: coreaudiod is not responding.\n"
                                    "The session and the audio device open as soon as it answers.\n"
                                    "If it lasts, a newly installed audio driver may be stuck: "
                                    "remove it or restart coreaudiod (sudo killall coreaudiod).",
                                    juce::dontSendNotification);
    }

    setVerticalLayout (settings.getBoolValue ("verticalLayout", false));
    setScenesCollapsed (settings.getBoolValue ("scenesCollapsed", false));
    setLiveMode (settings.getBoolValue ("liveMode", false));
    secondScreen = settings.getBoolValue ("secondScreen", true);
    LiveOverview::stripsPerLayer = settings.getIntValue ("overviewStrips", 8);
    setWantsKeyboardFocus (true);
    setSize (1440, 820);
    startTimerHz (30);

    updater = std::make_unique<update::Controller> (settings, [] (std::function<void()> launchInstaller)
    {
        // the installer starts only once the app really quits (after "save changes?")
        update::setPendingInstall (std::move (launchInstaller));
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    });

    commands.registerAllCommandsForTarget (this);
    commands.setFirstCommandTarget (this);
    appMenu.setApplicationCommandManagerToWatch (&commands);

   #if JUCE_MAC
    juce::PopupMenu extra;
    extra.addItem ("What's New...", [] { showWhatsNew (false); });
    extra.addItem ("Check for Updates...", [this] { updater->checkNow(); });
    extra.addItem ("Report a Problem...", [this] { problemreport::run (*session); });
    extra.addItem ("Export Logs...", [this] { logexport::run (*session); });
    extra.addSeparator();
    extra.addCommandItem (&commands, cmd::audioSettings, "Settings...");
    juce::MenuBarModel::setMacMainMenu (&appMenu, &extra);
   #endif

    // not for the command-line test modes (they never build the main window anyway)
    updater->checkAtStartup();

    // first start of a new version: show what changed since the version the user last saw
    // (a first install shows nothing: there is no "before")
    const auto current = update::currentVersion();
    const auto seen = settings.getValue (update::settingSeenVersion);

    if (seen != current)
    {
        const bool upgraded = seen.isNotEmpty() ? update::compareVersions (seen, current) < 0
                                                : settings.containsKey ("lastSession") || settings.containsKey ("verticalLayout");
        settings.setValue (update::settingSeenVersion, current);

        if (upgraded)
            juce::Timer::callAfterDelay (1500, [safe = juce::Component::SafePointer<MainComponent> (this), seen]
            {
                if (safe != nullptr)
                    showWhatsNew (true, seen);
            });
    }
}

void MainComponent::showWhatsNew (bool sinceUpdate, const juce::String& seenBefore)
{
    const auto md = update::bundledChangelog();
    const auto current = update::currentVersion();

    if (sinceUpdate)
    {
        const auto notes = update::changesBetween (md, seenBefore, current);

        if (notes.isNotEmpty())
            ChangelogWindow::show ("StageRack " + current + ": what's new", notes);
        return;
    }

    // the whole history, from this version back (not the intro above the first version)
    juce::String all;
    for (const auto& e : update::parseChangelog (md))
        if (update::compareVersions (e.version, current) <= 0)
            all << "## " << e.version << (e.date.isNotEmpty() ? juce::String::fromUTF8 (" \xe2\x80\x94 ") + e.date : juce::String())
                << "\n\n" << e.body << "\n\n";

    ChangelogWindow::show ("What's New in StageRack",
                           all.isNotEmpty() ? all.trim() : juce::String ("The release notes are missing from this build."));
}

MainComponent::~MainComponent()
{
    rackViewport.removeMouseListener (this);
    prepareToQuit();
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}

void MainComponent::prepareToQuit (bool armQuitWatchdog)
{
    if (quitPrepared)
        return;

    quitPrepared = true;
    stopTimer();
    coreaudio::stopProbe();
    autosave->cleanExit();   // the user already answered "save changes?"
    pluginManager.clearLoadingMarker();   // a creation still queued is not a crash
   #if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu (nullptr);
   #endif
    updater = nullptr;
    RackWindow::openRequest = nullptr;
    rackWindow = nullptr;
    rackView = nullptr;     // gives its embedded plugin editor back before the plugins go
    ChangelogWindow::closeAll();
    PluginWindow::closeAll();
    pluginWindow = nullptr;
    settingsWindow = nullptr;
    automixerWindow = nullptr;
    tempoWindow = nullptr;
    editGroupsWindow = nullptr;
    midiWindow = nullptr;
    midiOverlay = nullptr;
    midiForCallback = nullptr;
    saveMidiSettings();
    midi = nullptr;           // LEDs off

    session->removeChangeListener (this);
    edit->removeChangeListener (this);
    engine.getDeviceManager().removeChangeListener (this);

    // the device the user chose (not a fallback, never an empty state if CoreAudio never answered);
    // the guard goes before the device closes, or it would reopen it
    if (deviceGuard != nullptr)
    {
        if (auto* xml = deviceGuard->getPreferredState())
            pluginManager.getSettings().setValue ("audioDevice", xml);
        deviceGuard = nullptr;
    }

    pluginManager.saveAll();   // before any plugin is destroyed: a crash after this loses nothing

    if (armQuitWatchdog)
    {
        // Only teardown is left (device close, plugin destructors). If it never returns, quit
        // anyway: nothing is lost, and the user does not have to force quit.
        std::thread ([]
        {
            std::this_thread::sleep_for (std::chrono::seconds (quitTimeoutSeconds));
            std::fprintf (stderr, "StageRack: teardown took more than %d s (a plugin or the audio device did not return), quitting anyway\n", quitTimeoutSeconds);
            update::runPendingInstall();
            std::fflush (nullptr);
            std::_Exit (0);
        }).detach();
    }

    rackComponents.clear();
    if (audioReady)
        engine.getDeviceManager().closeAudioDevice();   // no callback while the plugins go
    engine.clearRacks();
    edit = nullptr;
    session = nullptr;        // the plugins are destroyed here

    pluginManager.saveAll();
}

//==============================================================================
void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg);
}

void MainComponent::resized()
{
    auto r = getLocalBounds();
    topBar->setBounds (r.removeFromTop (TopBar::preferredHeight));

    if (rackPageShown && rackView != nullptr)
    {
        sceneList->setVisible (false);
        scenesToggle.setVisible (false);
        rackViewport.setVisible (false);
        rackView->setBounds (r);
        coreAudioWaitLabel.setBounds (r.removeFromTop (120));
        if (midiOverlay != nullptr) midiOverlay->setBounds (getLocalBounds());
        return;
    }

    rackViewport.setVisible (true);

    const bool snapshots = features::has (features::snapshots);
    sceneList->setVisible (snapshots && ! scenesCollapsed);
    scenesToggle.setVisible (snapshots);

    if (snapshots)
    {
        if (! scenesCollapsed)
            sceneList->setBounds (r.removeFromLeft (240));

        scenesToggle.setBounds (r.removeFromLeft (16).reduced (0, 6));
    }
    rackViewport.setBounds (r.reduced (6, 6));
    coreAudioWaitLabel.setBounds (rackViewport.getBounds().removeFromTop (120));
    if (midiOverlay != nullptr) midiOverlay->setBounds (getLocalBounds());
    layoutRacks();
}

void MainComponent::setScenesCollapsed (bool collapsed)
{
    scenesCollapsed = collapsed;
    pluginManager.getSettings().setValue ("scenesCollapsed", collapsed);
    sceneList->setVisible (! collapsed);
    scenesToggle.collapsed = collapsed;
    scenesToggle.repaint();
    resized();
}

void MainComponent::lookAndFeelChanged()
{
    addRackButton.setColour (juce::TextButton::buttonColourId, theme::panel);
    addRackButton.setColour (juce::TextButton::textColourOffId, theme::textDim);
}

/** Switches every open window between the dark and light palette. */
void MainComponent::setLightTheme (bool light)
{
    theme::setLight (light);
    lnf.applyColours();

    auto& desktop = juce::Desktop::getInstance();

    for (int i = 0; i < desktop.getNumComponents(); ++i)
    {
        auto* c = desktop.getComponent (i);

        if (c == nullptr)
            continue;

        if (auto* w = dynamic_cast<juce::DocumentWindow*> (c))
            w->setBackgroundColour (theme::bg);

        c->sendLookAndFeelChange();
        c->repaint();
    }
}

void MainComponent::setLiveMode (bool on)
{
    liveModeOn = on;
    RackWindow::liveMode = on && features::has (features::liveView);
    pluginManager.getSettings().setValue ("liveMode", on);
    topBar->setLiveView (on);
    commands.commandStatusChanged();
}

void MainComponent::openRackWindow (int rackId, int slot)
{
    auto& engine = session->getEngine();
    if (engine.getNumRacks() == 0 || rackView == nullptr || ! features::has (features::liveView))
        return;

    if (rackId < 0)
    {
        rackId = engine.getRack (0).getId();
        for (int i = 0; i < engine.getNumRacks(); ++i)
            if (edit->isRackSelected (engine.getRack (i).getId()))
            {
                rackId = engine.getRack (i).getId();
                break;
            }
    }

    rackView->showRack (rackId, slot);

    if (! secondScreen)
        showRackPage (true);
    else
    {
        if (rackWindow == nullptr)
        {
            rackWindow = std::make_unique<RackWindow> (*rackView, pluginManager.getSettings());
            rackWindow->onClosed = [this] { commands.commandStatusChanged(); };
        }
        rackWindow->showOverview (false);
        rackWindow->present();
    }

    rackView->update();
    commands.commandStatusChanged();
}

bool MainComponent::isRackViewShown() const
{
    return rackPageShown || (rackWindow != nullptr && rackWindow->isVisible());
}

/** OVERVIEW: on the second screen its own Overview page; otherwise back to the racks here. */
void MainComponent::showOverview()
{
    if (secondScreen && rackWindow != nullptr && rackWindow->isVisible())
    {
        rackWindow->showOverview (true);
        commands.commandStatusChanged();
        return;
    }

    if (rackPageShown)
        showRackPage (false);

    if (rackWindow != nullptr && rackWindow->isVisible())
        rackWindow->closeButtonPressed();

    if (auto* top = getTopLevelComponent())
        top->toFront (true);
    commands.commandStatusChanged();
}

void MainComponent::showRackPage (bool show)
{
    if (rackView == nullptr)
        return;

    if (show)
    {
        if (rackWindow != nullptr)
        {
            rackWindow->detachView();
            rackWindow->setVisible (false);
        }
        if (rackView->getParentComponent() != this)
            addChildComponent (*rackView);
    }
    else
        rackView->releaseEditor();

    rackPageShown = show;
    rackView->setVisible (show);
    resized();
    if (show) rackView->toFront (false);
    commands.commandStatusChanged();
}

/** Where the Live view opens: its own window, for a second screen (default), or here, instead of the racks. */
void MainComponent::setSecondScreen (bool on)
{
    const bool wasShown = isRackViewShown();
    const auto rackId = rackView != nullptr ? rackView->selectedRack : -1;
    const auto slot = rackView != nullptr ? rackView->selectedSlot : -1;

    if (rackPageShown)
        showRackPage (false);
    if (rackWindow != nullptr && rackWindow->isVisible())
        rackWindow->closeButtonPressed();

    secondScreen = on;
    pluginManager.getSettings().setValue ("secondScreen", on);

    if (wasShown)
        openRackWindow (rackId, slot);
    commands.commandStatusChanged();
}

void MainComponent::setVerticalLayout (bool v)
{
    verticalLayout = v;
    pluginManager.getSettings().setValue ("verticalLayout", v);
    topBar->setVerticalLayout (v);
    rackViewport.setScrollBarsShown (! v, v);
    addRackButton.setButtonText (v ? "+" : "+  ADD RACK");

    for (auto* rc : rackComponents)
        rc->setVertical (v);

    layoutRacks();
}

void MainComponent::layoutRacks()
{
    auto depthOf = [this] (const Rack& r)
    {
        int d = 0;
        for (auto* f = r.folderId >= 0 ? engine.findRack (r.folderId) : nullptr; f != nullptr && d < 16;
             f = f->folderId >= 0 ? engine.findRack (f->folderId) : nullptr)
            ++d;
        return d;
    };

    const bool v = verticalLayout;
    const int across = v ? rackViewport.getMaximumVisibleHeight() : rackViewport.getMaximumVisibleWidth();
    int pos = 0;

    for (auto* rc : rackComponents)
    {
        // racks inside a closed folder are not shown (the folder still plays them)
        const bool shown = ! session->isHiddenInFolder (rc->getRack());
        rc->setVisible (shown);
        if (! shown) continue;

        if (pos > 0) pos += rc->getRack().folderId >= 0 ? 2 : 6;   // a folder's racks sit closer together
        const auto len = rc->getPreferredLength();
        const auto inset = depthOf (rc->getRack()) * folderStep;   // inside a folder: a step shorter, under its band

        if (v) rc->setBounds (pos, inset, len, across - inset);
        else   rc->setBounds (inset, pos, across - inset, len);
        pos += len;
    }

    // folder blocks: the folder rack + everything shown inside it
    rackContainer.vertical = v;
    rackContainer.folders.clear();

    for (int i = 0; i < rackComponents.size(); ++i)
    {
        auto* f = rackComponents[i];
        auto& fr = f->getRack();

        if (! fr.isFolder || ! f->isVisible())
            continue;

        auto block = f->getBounds();
        juce::Rectangle<int> members;

        for (int j = i + 1; j < rackComponents.size(); ++j)
        {
            auto* m = rackComponents[j];

            // members follow their folder (Session::normalizeFolders): stop at the first one outside
            bool inside = false;
            for (auto* p = m->getRack().folderId >= 0 ? engine.findRack (m->getRack().folderId) : nullptr; p != nullptr && ! inside;
                 p = p->folderId >= 0 ? engine.findRack (p->folderId) : nullptr)
                inside = p == &fr;

            if (! inside) break;
            if (m->isVisible()) members = members.isEmpty() ? m->getBounds() : members.getUnion (m->getBounds());
        }

        if (members.isEmpty())
            continue;   // closed (or empty): just the folder rack

        block = block.getUnion (members);
        const auto d = depthOf (fr) * folderStep;
        const auto band = v ? juce::Rectangle<int> (f->getRight() - 8, d, members.getRight() - f->getRight() + 8, folderStep - 3)
                            : juce::Rectangle<int> (d, f->getBottom() - 8, folderStep - 3, members.getBottom() - f->getBottom() + 8);
        rackContainer.folders.push_back ({ block, band, fr.colour, fr.name });
    }

    if (v)
    {
        addRackButton.setBounds (pos + 8, 0, 48, across);
        rackContainer.setSize (pos + 60, across);
    }
    else
    {
        addRackButton.setBounds (0, pos + 8, across, 40);
        rackContainer.setSize (across, pos + 56);
    }

    rackContainer.repaint();
}

void MainComponent::RackContainer::paint (juce::Graphics& g)
{
    for (auto& f : folders)
    {
        // a light tint behind the whole block, then the band that "holds" the racks
        g.setColour (f.colour.withAlpha (0.10f));
        g.fillRoundedRectangle (f.block.toFloat().expanded (2.0f), 7.0f);
        g.setColour (f.colour.withAlpha (0.45f));
        g.drawRoundedRectangle (f.block.toFloat().expanded (2.0f), 7.0f, 1.0f);

        g.setColour (f.colour.withAlpha (0.85f));
        g.fillRoundedRectangle (f.band.toFloat(), 4.0f);

        g.setColour (juce::Colours::black.withAlpha (0.8f));
        g.setFont (theme::font (10.0f, true));

        if (vertical)
        {
            g.drawText (f.name, f.band.withTrimmedLeft (14).reduced (4, 0), juce::Justification::centredLeft, true);
        }
        else
        {
            juce::Graphics::ScopedSaveState ss (g);
            g.addTransform (juce::AffineTransform::rotation (-juce::MathConstants<float>::halfPi, (float) f.band.getCentreX(), (float) f.band.getCentreY()));
            g.drawText (f.name, f.band.toFloat().withSizeKeepingCentre ((float) f.band.getHeight(), (float) f.band.getWidth()).reduced (14.0f, 0.0f),
                        juce::Justification::centredLeft, true);
        }
    }
}

void MainComponent::syncRacks()
{
    bool same = rackComponents.size() == engine.getNumRacks();

    for (int i = 0; same && i < engine.getNumRacks(); ++i)
        same = ! rackComponents[i]->isRackGone() && &rackComponents[i]->getRack() == &engine.getRack (i);

    if (! same)
    {
        // keep the components of the racks that are still there (rebuilding all of them took
        // seconds with 128 racks): only new racks get a new component
        juce::OwnedArray<RackComponent> old;
        old.swapWith (rackComponents);

        for (int i = 0; i < engine.getNumRacks(); ++i)
        {
            auto& rack = engine.getRack (i);
            RackComponent* rc = nullptr;

            for (int j = 0; j < old.size(); ++j)
                if (! old[j]->isRackGone() && &old[j]->getRack() == &rack)   // a new rack may reuse a dead one's address
                {
                    rc = old.removeAndReturn (j);
                    break;
                }

            if (rc != nullptr)
            {
                rackComponents.add (rc);
                rc->setIndex (i);
                rc->refresh();   // buses, routing menus may have changed
                continue;
            }

            rc = rackComponents.add (new RackComponent (*session, *edit, rack, i));
            rc->setVertical (verticalLayout);
            rc->onResized = [this] { layoutRacks(); };
            rackContainer.addAndMakeVisible (rc);
        }

        old.clear();   // removed racks
        layoutRacks();
    }
    else
    {
        for (auto* rc : rackComponents)
            rc->refresh();

        layoutRacks();   // a folder opened / closed
    }
}

void MainComponent::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (source == edit.get())
    {
        // selection only: repaint, no rebuild
        for (auto* rc : rackComponents)
            rc->repaint();
        return;
    }

    if (source == &engine.getDeviceManager())
    {
        // the chosen device is saved by DeviceGuard (a fallback device must never overwrite it)
        for (auto* rc : rackComponents)
            rc->refresh();

        topBar->repaint();
        return;
    }

    syncRacks();
    sceneList->refresh();
    topBar->refresh();
    commands.commandStatusChanged();   // Undo/Redo and the ticks in the menu bar
}

void MainComponent::runUiBench()
{
    const int n = juce::SystemStats::getEnvironmentVariable ("STAGERACK_UI_BENCH", "128").getIntValue();
    struct Step { const char* name; std::function<void()> fn; };
    auto steps = std::make_shared<std::vector<Step>>();

    // drawing what is on screen: every rack's picture redrawn (cache invalid), then scrolling
    auto redrawAll = [this]
    {
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        for (int k = 0; k < 10; ++k)
        {
            for (auto* rc : rackComponents) rc->repaint();
            (void) rackViewport.createComponentSnapshot (rackViewport.getLocalBounds(), true, 2.0f);
        }
        std::printf ("[ui-bench] redraw all racks (x10, %s) %7.1f ms each\n", verticalLayout ? "vertical" : "horizontal",
                     (juce::Time::getMillisecondCounterHiRes() - t0) / 10.0);
    };
    auto scrollAll = [this]
    {
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        const int count = 40;
        for (int k = 0; k < count; ++k)
        {
            if (verticalLayout) rackViewport.setViewPosition ((k * 37) % juce::jmax (1, rackContainer.getWidth() - rackViewport.getWidth()), 0);
            else                rackViewport.setViewPosition (0, (k * 37) % juce::jmax (1, rackContainer.getHeight() - rackViewport.getHeight()));
            (void) rackViewport.createComponentSnapshot (rackViewport.getLocalBounds(), true, 2.0f);
        }
        std::printf ("[ui-bench] scroll (x%d) %7.1f ms each\n", count, (juce::Time::getMillisecondCounterHiRes() - t0) / count);
        rackViewport.setViewPosition (0, 0);
    };
    steps->push_back ({ "redraw", redrawAll });
    steps->push_back ({ "scroll", scrollAll });
    steps->push_back ({ "layout", [this] { setVerticalLayout (! verticalLayout); } });
    steps->push_back ({ "redraw", redrawAll });
    steps->push_back ({ "scroll", scrollAll });
    steps->push_back ({ "layout", [this] { setVerticalLayout (! verticalLayout); } });
    if (n > 0)   // STAGERACK_UI_BENCH=0: drawing only
    {
        steps->push_back ({ "add racks", [this, n] { session->addRacks (n, false); } });
        steps->push_back ({ "add bus", [this] { session->addBus(); } });
        steps->push_back ({ "add rack", [this] { session->addRacks (1, false); } });
        steps->push_back ({ "markDirty", [this] { session->markDirty(); } });
        steps->push_back ({ "undo", [this] { session->undo(); } });
        steps->push_back ({ "add bus 2", [this] { session->addBus(); } });
    }
    auto index = std::make_shared<size_t> (0);
    auto next = std::make_shared<std::function<void()>>();
    juce::Component::SafePointer<MainComponent> safe (this);

    *next = [safe, steps, index, next]
    {
        if (safe == nullptr)
            return;

        if (*index >= steps->size())
        {
            std::printf ("[ui-bench] done\n");
            std::fflush (stdout);
            std::_Exit (0);
        }

        auto& st = (*steps)[(*index)++];
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        st.fn();
        const auto t1 = juce::Time::getMillisecondCounterHiRes();

        juce::MessageManager::callAsync ([safe, next, t0, t1, name = st.name]
        {
            if (safe == nullptr)
                return;
            const auto t2 = juce::Time::getMillisecondCounterHiRes();
            auto img = safe->createComponentSnapshot (safe->getLocalBounds(), true, 1.0f);   // full repaint
            const auto t3 = juce::Time::getMillisecondCounterHiRes();
            std::printf ("[ui-bench] %-10s racks %4d  action %7.1f ms  + async %7.1f ms  + paint %7.1f ms\n", name,
                         safe->engine.getNumRacks(), t1 - t0, t2 - t1, t3 - t2);
            std::fflush (stdout);
            juce::Timer::callAfterDelay (300, [next] { (*next)(); });
        });
    };

    (*next)();
}

void MainComponent::timerCallback()
{
    if (! audioReady && coreaudio::isReady())
    {
        audioReady = true;
        removeChildComponent (&coreAudioWaitLabel);
        startAudioDevice();
        midi->openDevices();

        // unless the user already started working while we waited
        if (session->getFile() == juce::File() && session->getDocumentGeneration() == waitingGeneration)
            loadStartupSession();
        else
            autosave->start();

        topBar->repaint();
    }

    // plugins can change their latency at any time: re-check groups twice a second
    if (++latencyCheckCounter % 15 == 0)
    {
        engine.updateLatencyCompensation();
        session->watchHops();
    }

    // parked instances (re-spread leftovers, removed plugins): freed when undo no longer needs them
    if (latencyCheckCounter % 6 == 0)
        session->tidyParkedPlugins();

    // dropouts of the audio thread -> dropouts.log (with what the Mac was doing then)
    dropoutLog->poll ([this] (int id) { auto* r = engine.findRack (id); return r != nullptr ? r->name : juce::String (id); },
                      [this]
                      {
                          juce::String c = session->getFile().getFileName();
                          if (auto* dev = engine.getDeviceManager().getCurrentAudioDevice())
                              c << "  " << dev->getName() << " " << dev->getCurrentBufferSizeSamples() << " smp";
                          c << "  " << engine.getNumRacks() << " racks";
                          // what this run was: the dev and the official app both write "0.13.0-beta" (build date, path, switches)
                          const auto exe = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
                          c << "  | built " << exe.getLastModificationTime().formatted ("%Y-%m-%d %H:%M") << "  "
                            << exe.getParentDirectory().getParentDirectory().getParentDirectory().getFullPathName()
                            << "  | workgroup " << (engine.hasWorkgroup() ? "yes" : "NO")
                            << ", true-bypass " << (features::has (features::trueBypass) ? "on" : "off")
                            << ", other StageRack apps " << systemhealth::otherStageRackCount()
                            << ", Mac up " << juce::String (juce::Time::getMillisecondCounterHiRes() / 3600000.0, 1) << " h";
                          return c;
                      });

    // Opening a session loads and aligns plugins (heavy work, a few glitches are normal and
    // nothing is playing yet): the counter shown starts once that is over. The log keeps all.
    {
        const bool settling = ! audioReady || session->getPendingLoads() > 0 || session->isRespreading();
        if (settling && ! sessionSettling)
            dropoutLog->note ("loading / aligning plugins");
        if (sessionSettling && ! settling)
        {
            engine.dropouts.clearCounters();
            dropoutLog->note ("session ready: counter restarted");
        }
        sessionSettling = settling;

        // chains that do not fit the buffer: the top bar suggests a bigger one
        if (auto* dev = engine.getDeviceManager().getCurrentAudioDevice(); dev != nullptr && ! settling)
            engine.budget.update (TempoEngine::nowSec(), dev->getCurrentBufferSizeSamples(), dev->getCurrentSampleRate(),
                                  dev->getAvailableBufferSizes(), engine.getAverageLoad());
        else
            engine.budget.reset();

        // test hook: STAGERACK_TEST_DUP="n,ms": duplicate the first rack n times, one every ms (the user's Cmd+D in a row), in the real GUI
        if (! settling && testDupLeft != 0)
        {
            if (testDupLeft < 0)
            {
                const auto e = juce::SystemStats::getEnvironmentVariable ("STAGERACK_TEST_DUP", {});
                testDupLeft = e.isNotEmpty() ? e.upToFirstOccurrenceOf (",", false, false).getIntValue() : 0;
                testDupEvery = e.fromFirstOccurrenceOf (",", false, false).getIntValue();
                testDupAt = juce::Time::getMillisecondCounterHiRes() + 8000.0;   // let the session settle first
                if (testDupLeft > 0) dropoutLog->note ("TEST: duplicating the first rack " + juce::String (testDupLeft) + " times");
            }
            else if (juce::Time::getMillisecondCounterHiRes() >= testDupAt && engine.getNumRacks() > 0)
            {
                session->duplicateRacks ({ engine.getRack (0).getId() });
                testDupAt = juce::Time::getMillisecondCounterHiRes() + juce::jmax (100, testDupEvery);
                --testDupLeft;
                dropoutLog->note ("TEST: rack duplicated");
            }
        }

        if (! settling && ! uiBenchStarted && juce::SystemStats::getEnvironmentVariable ("STAGERACK_UI_BENCH", {}).isNotEmpty())
        {
            uiBenchStarted = true;
            runUiBench();
        }
    }

    engine.tempo.poll();   // audio taps / beat tracking (timestamps are exact: the timer's lag doesn't matter)
    engine.tempoOut.update();   // MIDI / OSC out of the tempos: settings, devices
    topBar->updateMeters();
    edit->syncGroupParameters();   // a knob turned in a plugin window: same knob in its edit group

    // only the racks in view: one scrolled away would redraw meters / texts nobody sees (and
    // spoil its cached picture), 30 times a second each; it catches up when it scrolls in
    const auto view = rackViewport.getViewArea().expanded (40);

    // STAGERACK_UI_SIMLIVE=1: meters and automix gains move as with live mics (UI cost tests
    // without audio: with silent inputs nothing on the racks is ever redrawn)
    static const bool simLive = juce::SystemStats::getEnvironmentVariable ("STAGERACK_UI_SIMLIVE", {}).isNotEmpty();
    static const bool paintStats = juce::SystemStats::getEnvironmentVariable ("STAGERACK_PAINT_STATS", {}).isNotEmpty();
    if (paintStats && latencyCheckCounter % 30 == 0)
    {
        extern void dumpPaintStats();
        dumpPaintStats();
    }

    if (simLive)
    {
        auto& rnd = juce::Random::getSystemRandom();
        for (auto* rc : rackComponents)
        {
            auto& r = rc->getRack();
            for (int c = 0; c < 2; ++c)
            {
                r.inMeter[c].push (rnd.nextFloat() * 0.8f);
                r.outMeter[c].push (rnd.nextFloat() * 0.8f);
            }
            r.automixGainDb = -40.0f * rnd.nextFloat();
        }
    }

    for (auto* rc : rackComponents)
        if (rc->isShowing() && ! rc->isRackGone() && rc->getBounds().intersects (view))
            rc->updateMeters();

    if (rackWindow != nullptr && rackWindow->isVisible())
        rackWindow->update();
    else if (rackView != nullptr && rackView->isShowing())
        rackView->update();

    // MIDI bank ring on the racks: redraw when the bank moves or bank mappings come / go
    const int bankMappings = midi->hasBankMappings() ? 1 : 0;
    if (midi->getBankOffset() != shownBankOffset || bankMappings != shownBankMappings)
    {
        shownBankOffset = midi->getBankOffset();
        shownBankMappings = bankMappings;
        for (auto* rc : rackComponents)
            rc->repaint();
    }
}

bool MainComponent::keyStateChanged (bool)
{
    tapKeys->keyStateChanged();
    return false;
}

bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    // tap tempo keys first (plain keys only; repeats of a held key are not taps)
    const bool tempoOn = features::has (features::tempo), midiOn = features::has (features::midi),
               snapshotsOn = features::has (features::snapshots);

    if (tempoOn && tapKeys->keyPressed (engine.tempo, key))
        return true;

    if (key == juce::KeyPress ('t', juce::ModifierKeys::commandModifier, 0)) { if (tempoOn) openTempo(); return true; }
    if (key == juce::KeyPress ('m', juce::ModifierKeys::commandModifier, 0)) { if (midiOn) setMidiMapMode (! midi->isMapMode()); return true; }
    if (key == juce::KeyPress ('m', juce::ModifierKeys::commandModifier | juce::ModifierKeys::altModifier, 0)) { if (midiOn) openMidiWindow(); return true; }

    const auto cmd = juce::ModifierKeys::commandModifier;

    if (key == juce::KeyPress::rightKey || key == juce::KeyPress::spaceKey || key == juce::KeyPress::pageDownKey)
    {
        if (snapshotsOn) session->stepScene (1);
        return true;
    }

    if (key == juce::KeyPress::leftKey || key == juce::KeyPress::pageUpKey)
    {
        if (snapshotsOn) session->stepScene (-1);
        return true;
    }

    if (key == juce::KeyPress ('s', cmd | juce::ModifierKeys::shiftModifier, 0))
    {
        if (! snapshotsOn) return true;
        if (session->getCurrentScene() >= 0)
            session->storeScene (session->getCurrentScene());
        return true;
    }

    const auto alt = juce::ModifierKeys::altModifier;
    const auto shift = juce::ModifierKeys::shiftModifier;

    // editing
    if (key == juce::KeyPress ('z', cmd, 0))         { session->undo(); return true; }
    if (key == juce::KeyPress ('z', cmd | shift, 0)) { session->redo(); return true; }
    if (key == juce::KeyPress ('b', cmd | alt, 0))   { toggleShowMode(); return true; }
    if (key == juce::KeyPress ('m', cmd | shift, 0)) { engine.masterMuted = ! engine.masterMuted.load(); topBar->updateMeters(); return true; }
    if (key == juce::KeyPress ('g', cmd | shift, 0)) { commands.invokeDirectly (cmd::editGroupsOn, false); return true; }   // perform() checks the feature
    if (key == juce::KeyPress ('b', cmd | shift, 0)) { commands.invokeDirectly (cmd::addBus, false); return true; }
    if (key == juce::KeyPress ('g', cmd, 0))         { commands.invokeDirectly (cmd::groupFolder, false); return true; }
    if (key == juce::KeyPress ('l', cmd | shift, 0)) { commands.invokeDirectly (cmd::liveView, false); return true; }
    if (key == juce::KeyPress ('r', cmd | shift, 0)) { commands.invokeDirectly (cmd::rackWindow, false); return true; }
    if (key == juce::KeyPress ('c', cmd, 0)) { edit->copy(); return true; }
    if (key == juce::KeyPress ('v', cmd, 0)) { edit->paste(); return true; }
    if (key == juce::KeyPress ('d', cmd, 0)) { edit->duplicate(); return true; }
    if (key == juce::KeyPress ('a', cmd, 0)) { edit->selectAllRacks(); return true; }
    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey) { edit->deleteSelection(); return true; }
    if (key == juce::KeyPress::escapeKey) { edit->clearSelection(); return true; }

    // consecutive I/O on the selected racks
    if (key == juce::KeyPress ('i', cmd | alt, 0))   { edit->consecutiveInputs (false); return true; }
    if (key == juce::KeyPress ('i', cmd | shift, 0)) { edit->consecutiveInputs (true); return true; }
    if (key == juce::KeyPress ('o', cmd | alt, 0))   { edit->consecutiveOutputs (false); return true; }
    if (key == juce::KeyPress ('o', cmd | shift, 0)) { edit->consecutiveOutputs (true); return true; }

    // rack size (selected racks, or all)
    if (key == juce::KeyPress ('=', cmd, 0) || key == juce::KeyPress ('+', cmd, 0) || key == juce::KeyPress ('=', cmd | shift, 0))
    {
        edit->resizeTargets (1.15f);
        return true;
    }
    if (key == juce::KeyPress ('-', cmd, 0)) { edit->resizeTargets (1.0f / 1.15f); return true; }

    if (key == juce::KeyPress ('l', cmd, 0)) { setScenesCollapsed (! scenesCollapsed); return true; }
    if (key == juce::KeyPress ('s', cmd, 0)) { saveSession (false); return true; }
    if (key == juce::KeyPress ('o', cmd, 0)) { openSession(); return true; }
    if (key == juce::KeyPress ('n', cmd, 0)) { newSession(); return true; }
    if (key == juce::KeyPress ('r', cmd, 0)) { session->addRack(); return true; }

    // 1..9 recall scenes directly
    if (! key.getModifiers().isAnyModifierKeyDown())
    {
        const auto c = key.getTextCharacter();

        if (c >= '1' && c <= '9')
        {
            session->recallScene (c - '1');
            return true;
        }
    }

    return false;
}

//==============================================================================
void MainComponent::startAudioDevice()
{
    deviceGuard = std::make_unique<DeviceGuard> (engine, pluginManager.getSettings().getXmlValue ("audioDevice"));
    deviceGuard->onPreferredChanged = [this] (const juce::XmlElement& xml)
    {
        pluginManager.getSettings().setValue ("audioDevice", &xml);
    };
    deviceGuard->askUseBuiltIn = [this] (std::function<void (bool)> answer)
    {
        auto options = juce::MessageBoxOptions()
            .withIconType (juce::MessageBoxIconType::WarningIcon)
            .withTitle ("No audio interface chosen")
            .withMessage ("The only audio device available is the Mac's own (built-in speakers / microphone).\n\n"
                          "StageRack does not use it by itself: speakers and microphone in the same room can feed back.\n"
                          "Choose your interface in Settings, or use the built-in devices anyway.")
            .withButton ("Open Settings", 1)
            .withButton ("Use built-in anyway", 2)
            .withAssociatedComponent (this);

        juce::AlertWindow::showAsync (options, juce::ModalCallbackFunction::create (
            [safe = juce::Component::SafePointer<MainComponent> (this), answer] (int result)
            {
                answer (result == 2);
                if (result == 1 && safe != nullptr)
                    safe->openSettings();
            }));
    };
    deviceGuard->setAutoReopen (showmode::Options::load (pluginManager.getSettings()).reopenAudio);

    if (guardian::restartKind() == guardian::Restart::engineStopped)
        deviceGuard->hold ("Audio STOPPED after crashes: Audio menu > Start Audio");   // crash loop: nothing opens until the user says so
    else
        deviceGuard->start();

    engine.getDeviceManager().addChangeListener (this);
}

void MainComponent::loadStartupSession()
{
    // The previous run died while a plugin was being created: reopening the same session would
    // crash again (e.g. an AU after a licence engine update). Leave that plugin out unless
    // the user wants to try it: its slots keep it, shown NOT LOADED.
    auto crashed = Autosave::previousRunCrashed() ? pluginManager.takeCrashedWhileLoading()
                                                  : (pluginManager.clearLoadingMarker(), juce::Array<juce::PluginDescription>());

    if (crashed.isEmpty())
    {
        loadStartupSessionNow();
        return;
    }

    juce::StringArray names;
    for (auto& d : crashed)
    {
        pluginManager.setCrashOnLoad (d, true);
        names.add ("\"" + d.name + "\" (" + d.manufacturerName + " " + d.pluginFormatName
                   + (d.version.isNotEmpty() ? " " + d.version : juce::String()) + ")");
    }

    if (guardian::wasRestarted())
    {
        // reopened by the crash guardian, nobody at the keyboard: leave the offending plugin out (its slots keep it, NOT LOADED)
        loadStartupSessionNow();
        return;
    }

    session->newSession();
    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, "StageRack closed while loading a plugin",
        names.joinIntoString ("\n") + " crashed StageRack while it was being loaded.\n\n"
        "Open the session without it, and without the other plugins of the same package "
        "(same maker, format and version: they usually crash the same way)?\n\n"
        "Their slots keep the plugin and its settings (shown NOT LOADED; right-click to try again), "
        "the rest of the session works normally.\n\n"
        "If the plugin has its own installer or licence manager, update it from there.",
        "Open without it", "Try again", this,
        juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<MainComponent> (this), crashed] (int result)
        {
            if (safe == nullptr)
                return;

            if (result != 1)
                for (auto& d : crashed)
                    safe->pluginManager.setCrashOnLoad (d, false);

            safe->loadStartupSessionNow();
        }));
}

void MainComponent::loadStartupSessionNow()
{
    // The last run did not end normally: offer the problem report once the window is up (nothing is sent by itself)
    if (Autosave::previousRunCrashed() && ! guardian::wasRestarted())
        juce::Timer::callAfterDelay (6000, [safe = juce::Component::SafePointer<MainComponent> (this)]
        {
            if (safe == nullptr)
                return;

            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "StageRack did not close normally",
                "The last run ended unexpectedly. Would you like to report it?\n\n"
                "You will see exactly what would be shared (version, Mac, plugin names, logs) before anything leaves your Mac; "
                "your name, computer name and file paths are removed.",
                "Report...", "Not now", safe,
                juce::ModalCallbackFunction::create ([safe] (int r)
                {
                    if (r == 1 && safe != nullptr)
                        problemreport::run (*safe->session);
                }));
        });

    // Reopen the last session: after a crash or reboot at a gig you're back in one click.
    // If the previous run crashed with unsaved changes, offer the autosave first (before
    // creating any plugin: loading the session twice would be slow).
    if (auto rec = Autosave::previousRunCrashed() ? Autosave::readRecovered() : Autosave::Recovered {}; rec.root.isValid())
    {
        session->newSession();

        if (guardian::wasRestarted())
        {
            // reopened by the crash guardian: restore without asking (nobody is at the keyboard)
            session->loadFromTree (rec.root, rec.sourceFile.existsAsFile() ? rec.sourceFile : juce::File(), true);
            autosave->start();
        }
        else
            offerRecovery (std::move (rec));
    }
    else
    {
        openLastSession();
        autosave->start();
    }
}

void MainComponent::openLastSession()
{
    const juce::File last (pluginManager.getSettings().getValue ("lastSession"));

    if (last.existsAsFile())
        session->loadFrom (last);
    else
        session->newSession();
}

void MainComponent::offerRecovery (Autosave::Recovered rec)
{
    const auto when = rec.savedAt.toString (rec.savedAt.toString (true, false) != juce::Time::getCurrentTime().toString (true, false),
                                            true, false, true);
    const auto name = rec.sourceFile.existsAsFile() ? "\"" + rec.sourceFile.getFileName() + "\"" : juce::String ("the untitled session");

    juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::WarningIcon, "StageRack did not quit normally",
        "Changes to " + name + " were saved automatically at " + when + " but not saved to the session file.\n\n"
        "Restore them?",
        "Restore", "Open last saved", this,
        juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<MainComponent> (this), rec] (int result)
        {
            if (safe == nullptr)
                return;

            if (result == 1)
            {
                safe->session->loadFromTree (rec.root, rec.sourceFile.existsAsFile() ? rec.sourceFile : juce::File(), true);
            }
            else
            {
                // keep it aside, in case it was the wrong button
                const auto f = Autosave::getAutosaveFile();
                f.moveFileTo (f.getSiblingFile ("Autosave (not restored).stagerack"));
                safe->openLastSession();
            }

            safe->autosave->start();
        }));
}

void MainComponent::newSession()
{
    PluginWindow::closeAll();
    session->newSession();
    pluginManager.getSettings().removeValue ("lastSession");
}

void MainComponent::openSession()
{
    chooser = std::make_unique<juce::FileChooser> ("Open StageRack session",
                                                   juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                   "*.stagerack");

    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this] (const juce::FileChooser& fc)
        {
            const auto f = fc.getResult();

            if (f.existsAsFile())
            {
                PluginWindow::closeAll();
                session->loadFrom (f);
                pluginManager.getSettings().setValue ("lastSession", f.getFullPathName());
            }
        });
}

void MainComponent::saveSession (bool saveAs)
{
    if (! saveAs && session->getFile().existsAsFile())
    {
        session->saveTo (session->getFile());
        return;
    }

    chooser = std::make_unique<juce::FileChooser> ("Save StageRack session",
                                                   juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                                                       .getChildFile ("Show.stagerack"),
                                                   "*.stagerack");

    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
        [this] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();

            if (f == juce::File())
                return;

            f = f.withFileExtension (".stagerack");

            if (session->saveTo (f))
                pluginManager.getSettings().setValue ("lastSession", f.getFullPathName());
        });
}

//==============================================================================
// Menu bar
juce::StringArray MainComponent::AppMenu::getMenuBarNames()
{
    if (features::has (features::snapshots))
        return { "File", "Edit", "Rack", "Snapshot", "Audio", "View" };
    return { "File", "Edit", "Rack", "Audio", "View" };
}

juce::PopupMenu MainComponent::commandItems (std::initializer_list<juce::CommandID> ids)
{
    juce::PopupMenu m;

    for (auto id : ids)
    {
        if (id == 0)
        {
            m.addSeparator();
            continue;
        }

        if (const auto f = cmd::featureOf (id); f >= 0 && ! features::has ((features::Feature) f))
            continue;   // switched off in SETTINGS > Features

        juce::ApplicationCommandInfo info (id);
        getCommandInfo (id, info);

        juce::PopupMenu::Item item (info.shortName);
        item.itemID = (int) id;
        item.commandManager = &commands;
        item.isEnabled = (info.flags & juce::ApplicationCommandInfo::isDisabled) == 0;
        item.isTicked = (info.flags & juce::ApplicationCommandInfo::isTicked) != 0;
        item.customCallback = new KeyOriginCallback();   // remembers keyboard vs click
        m.addItem (item);
    }

    return m;
}

juce::PopupMenu MainComponent::AppMenu::getMenuForIndex (int, const juce::String& menuName)
{
    // by name: the Snapshot menu is not there when snapshots are switched off
    const int index = juce::StringArray { "File", "Edit", "Rack", "Snapshot", "Audio", "View" }.indexOf (menuName);

    switch (index)
    {
        case 0:
        {
            auto m = owner.commandItems ({ cmd::newSession, cmd::openSession, 0, cmd::saveSession, cmd::saveSessionAs });
            m.addSeparator();
            m.addItem ("Report a Problem...", [&s = *owner.session] { problemreport::run (s); });
            m.addItem ("Export Logs...", [&s = *owner.session] { logexport::run (s); });   // a zip to send from anywhere
            return m;
        }
        case 1:  return owner.commandItems ({ cmd::undo, cmd::redo, 0, cmd::copy, cmd::paste, cmd::duplicate, cmd::deleteSelection, 0,
                                              cmd::selectAll, cmd::deselect, 0,
                                              cmd::consecutiveInMono, cmd::consecutiveInStereo, cmd::consecutiveOutMono, cmd::consecutiveOutStereo });
        case 2:  return owner.commandItems ({ cmd::addRack, cmd::addRacks, cmd::addBus, cmd::groupFolder, 0, cmd::routingOnOff, 0, cmd::biggerRacks, cmd::smallerRacks, 0, cmd::editGroupsWindow, cmd::editGroupsOn });
        case 3:  return owner.commandItems ({ cmd::nextScene, cmd::prevScene, 0, cmd::storeScene, cmd::addScene });
        case 4:
        {
            auto m = owner.commandItems ({ cmd::masterMute, cmd::automixOnOff, cmd::tapMaster, cmd::addTempo, 0, cmd::audioSettings, cmd::pluginManager });

            if (owner.deviceGuard != nullptr && owner.deviceGuard->canStartNow())
            {
                m.addSeparator();
                m.addItem ("Start Audio", [safe = juce::Component::SafePointer<MainComponent> (&owner)]
                {
                    if (safe != nullptr && safe->deviceGuard != nullptr) { safe->deviceGuard->startNow(); safe->appMenu.menuItemsChanged(); }
                });
            }

            if (features::has (features::showMode))
            {
                m.addSeparator();
                m.addItem ("Show Mode  (Cmd+Alt+B)", true, showmode::Controller::get().isActive(), [safe = juce::Component::SafePointer<MainComponent> (&owner)]
                {
                    if (safe != nullptr) safe->toggleShowMode();
                });
            }

            return m;
        }
        case 5:
        {
            auto m = owner.commandItems ({ cmd::liveView, cmd::rackWindow, cmd::secondScreen, 0, cmd::toggleLayout, cmd::toggleScenes, cmd::automixerWindow, cmd::tempoWindow, 0,
                                           cmd::midiMap, cmd::midiWindow, 0, cmd::lightTheme, cmd::tintRacks, cmd::sendKnobs });
            m.addSeparator();
            m.addSubMenu ("Rack View", rackViewMenu (*owner.session));
            return m;
        }
        default: return {};
    }
}

void MainComponent::getAllCommands (juce::Array<juce::CommandID>& ids)
{
    for (juce::CommandID id = cmd::newSession; id <= cmd::lastCommand; ++id)
        ids.add (id);
}

void MainComponent::getCommandInfo (juce::CommandID id, juce::ApplicationCommandInfo& info)
{
    const auto c = juce::ModifierKeys::commandModifier, s = juce::ModifierKeys::shiftModifier, a = juce::ModifierKeys::altModifier;
    const bool hasSelection = ! edit->targetRacks().isEmpty();
    auto set = [&] (const juce::String& name, const juce::String& category, int key = 0, int mods = 0)
    {
        info.setInfo (name, name, category, 0);
        if (key != 0)
            info.addDefaultKeypress (key, mods);
    };

    switch (id)
    {
        case cmd::newSession:          set ("New Session", "File", 'n', c); break;
        case cmd::openSession:         set ("Open...", "File", 'o', c); break;
        case cmd::saveSession:         set ("Save", "File", 's', c); break;
        case cmd::saveSessionAs:       set ("Save As...", "File", 's', c | a); break;
        case cmd::undo:                set (session->canUndo() ? "Undo" : "Can't Undo", "Edit", 'z', c); info.setActive (session->canUndo()); break;
        case cmd::redo:                set (session->canRedo() ? "Redo" : "Can't Redo", "Edit", 'z', c | s); info.setActive (session->canRedo()); break;
        case cmd::copy:                set ("Copy", "Edit", 'c', c); break;
        case cmd::paste:               set ("Paste", "Edit", 'v', c); break;
        case cmd::duplicate:           set ("Duplicate", "Edit", 'd', c); break;
        case cmd::deleteSelection:     set ("Delete", "Edit", juce::KeyPress::backspaceKey, 0); break;
        case cmd::selectAll:           set ("Select All Racks", "Edit", 'a', c); break;
        case cmd::deselect:            set ("Deselect", "Edit"); break;
        case cmd::consecutiveInMono:   set ("Consecutive Inputs (mono)", "Edit", 'i', c | a); info.setActive (hasSelection); break;
        case cmd::consecutiveInStereo: set ("Consecutive Inputs (stereo)", "Edit", 'i', c | s); info.setActive (hasSelection); break;
        case cmd::consecutiveOutMono:  set ("Consecutive Outputs (mono)", "Edit", 'o', c | a); info.setActive (hasSelection); break;
        case cmd::consecutiveOutStereo:set ("Consecutive Outputs (stereo)", "Edit", 'o', c | s); info.setActive (hasSelection); break;
        case cmd::addRack:             set ("Add Rack", "Rack", 'r', c); break;
        case cmd::addRacks:            set ("Add Several Racks...", "Rack"); break;
        case cmd::biggerRacks:         set ("Bigger Racks", "Rack", '=', c); break;
        case cmd::smallerRacks:        set ("Smaller Racks", "Rack", '-', c); break;
        case cmd::nextScene:           set ("Next Snapshot", "Snapshot"); break;
        case cmd::prevScene:           set ("Previous Snapshot", "Snapshot"); break;
        case cmd::storeScene:          set ("Store Snapshot", "Snapshot", 's', c | s); info.setActive (session->getCurrentScene() >= 0); break;
        case cmd::addScene:            set ("New Snapshot", "Snapshot"); break;
        case cmd::masterMute:          set ("Mute All Outputs", "Audio", 'm', c | s); info.setTicked (engine.masterMuted.load()); break;
        case cmd::automixOnOff:        set ("Automixer On", "Audio"); info.setTicked (engine.automixEnabled.load()); break;
        case cmd::audioSettings:       set ("Settings...", "Audio", ',', c); break;
        case cmd::pluginManager:       set ("Plugin Manager...", "Audio"); break;
        case cmd::toggleLayout:        set ("Vertical Racks", "View"); info.setTicked (verticalLayout); break;
        case cmd::toggleScenes:        set ("Snapshot List", "View", 'l', c); info.setTicked (! scenesCollapsed); break;
        case cmd::automixerWindow:     set ("Automixer Window", "View"); break;
        case cmd::tempoWindow:         set ("Tempo Window", "View", 't', c); break;
        case cmd::tapMaster:           set ("Tap Master Tempo", "Audio"); break;
        case cmd::addTempo:            set ("Add Tap Tempo", "Audio"); info.setActive (engine.tempo.getNumTempos() < TempoEngine::maxTempos); break;
        case cmd::editGroupsWindow:    set ("Edit Groups...", "Rack"); break;
        case cmd::routingOnOff:        set ("Buses and Sends", "Rack"); info.setTicked (engine.isRoutingEnabled()); break;
        case cmd::addBus:              set ("Add Bus", "Rack", 'b', c | s); info.setActive (engine.firstFreeBus() > 0); break;
        case cmd::groupFolder:         set ("Group Into Folder", "Rack", 'g', c); info.setActive (engine.firstFreeBus() > 0 && engine.getNumRacks() > 0); break;
        case cmd::lightTheme:          set ("Light Theme", "View"); info.setTicked (theme::light); break;
        case cmd::midiMap:             set ("MIDI Map Mode", "View", 'm', c); info.setTicked (midi != nullptr && midi->isMapMode()); break;
        case cmd::midiWindow:          set ("MIDI Window...", "View", 'm', c | a); break;
        case cmd::tintRacks:           set ("Tinted Racks", "View"); info.setTicked (theme::tintRacks); break;
        case cmd::sendKnobs:           set ("Sends as Knobs", "View"); info.setTicked (SendsPanel::knobStyle); break;
        case cmd::liveView:            set ("Live Mode (Plugins in the Rack Window)", "View", 'l', c | s); info.setTicked (liveModeOn); break;
        case cmd::rackWindow:          set ("Live Rack View", "View", 'r', c | s); info.setActive (engine.getNumRacks() > 0);
                                       info.setTicked (isRackViewShown()); break;
        case cmd::secondScreen:        set ("Second Screen (Live View in Its Own Window)", "View"); info.setTicked (secondScreen); break;
        case cmd::editGroupsOn:
        {
            bool anyUsed = false, anyOn = false;
            for (int g = 1; g <= Rack::maxEditGroups; ++g)
                if (session->numRacksInEditGroup (g) > 0) { anyUsed = true; anyOn = anyOn || session->isEditGroupActive (g); }
            set ("Edit Groups Active", "Rack", 'g', c | s);
            info.setActive (anyUsed);
            info.setTicked (anyOn);
            break;
        }
        default: break;
    }

    if (const auto f = cmd::featureOf (id); f >= 0 && ! features::has ((features::Feature) f))
        info.setActive (false);   // no shortcut either
}

bool MainComponent::perform (const InvocationInfo& info)
{
    if (const auto f = cmd::featureOf (info.commandID); f >= 0 && ! features::has ((features::Feature) f))
        return true;

    // a shortcut typed in a plugin or settings window reaches the menu bar if that window did not
    // use it: never let it edit the racks (it would undo or delete something out of sight)
    if (cmd::isRackEdit (info.commandID) && KeyOriginCallback::lastWasKey)
    {
        KeyOriginCallback::lastWasKey = false;
        if (auto* peer = getPeer(); peer == nullptr || ! peer->isFocused())
            return true;
    }

    KeyOriginCallback::lastWasKey = false;

    switch (info.commandID)
    {
        case cmd::newSession:          newSession(); break;
        case cmd::openSession:         openSession(); break;
        case cmd::saveSession:         saveSession (false); break;
        case cmd::saveSessionAs:       saveSession (true); break;
        case cmd::undo:                session->undo(); break;
        case cmd::redo:                session->redo(); break;
        case cmd::copy:                edit->copy(); break;
        case cmd::paste:               edit->paste(); break;
        case cmd::duplicate:           edit->duplicate(); break;
        case cmd::deleteSelection:     edit->deleteSelection(); break;
        case cmd::selectAll:           edit->selectAllRacks(); break;
        case cmd::deselect:            edit->clearSelection(); break;
        case cmd::consecutiveInMono:   edit->consecutiveInputs (false); break;
        case cmd::consecutiveInStereo: edit->consecutiveInputs (true); break;
        case cmd::consecutiveOutMono:  edit->consecutiveOutputs (false); break;
        case cmd::consecutiveOutStereo:edit->consecutiveOutputs (true); break;
        case cmd::addRack:             session->addRack(); break;
        case cmd::addRacks:            showAddRacksMenu(); break;
        case cmd::biggerRacks:         edit->resizeTargets (1.15f); break;
        case cmd::smallerRacks:        edit->resizeTargets (1.0f / 1.15f); break;
        case cmd::nextScene:           session->stepScene (1); break;
        case cmd::prevScene:           session->stepScene (-1); break;
        case cmd::storeScene:          if (session->getCurrentScene() >= 0) session->storeScene (session->getCurrentScene()); break;
        case cmd::addScene:            session->addScene ("Snapshot " + juce::String (session->getNumScenes() + 1)); break;
        case cmd::masterMute:          engine.masterMuted = ! engine.masterMuted.load(); topBar->updateMeters(); break;
        case cmd::automixOnOff:        engine.automixEnabled = ! engine.automixEnabled.load(); session->markDirty(); break;
        case cmd::audioSettings:       openSettings(); break;
        case cmd::pluginManager:       openPluginManager(); break;
        case cmd::toggleLayout:        setVerticalLayout (! verticalLayout); break;
        case cmd::liveView:            setLiveMode (! liveModeOn); break;
        case cmd::secondScreen:        setSecondScreen (! secondScreen); break;
        case cmd::rackWindow:
            if (isRackViewShown()) showOverview();
            else openRackWindow();
            break;
        case cmd::toggleScenes:        setScenesCollapsed (! scenesCollapsed); break;
        case cmd::automixerWindow:     openAutomixer(); break;
        case cmd::tempoWindow:         openTempo(); break;
        case cmd::tapMaster:           engine.tempo.tapNow (0, TempoEngine::srcButton); break;
        case cmd::addTempo:            session->addTempo(); break;
        case cmd::editGroupsWindow:    openEditGroups(); break;
        case cmd::routingOnOff:        session->setRoutingEnabled (! engine.isRoutingEnabled()); break;
        case cmd::addBus:              session->addBus(); break;
        case cmd::groupFolder:
        {
            auto ids = edit->targetRacks();
            if (! ids.isEmpty()) session->groupIntoFolder (ids);
            break;
        }
        case cmd::lightTheme:          toggleLightTheme(); break;
        case cmd::midiMap:             setMidiMapMode (! midi->isMapMode()); break;
        case cmd::midiWindow:          openMidiWindow(); break;
        case cmd::sendKnobs:
            SendsPanel::knobStyle = ! SendsPanel::knobStyle;
            sendStyleChanged();
            break;
        case cmd::tintRacks:
            theme::tintRacks = ! theme::tintRacks;
            pluginManager.getSettings().setValue ("tintRacks", theme::tintRacks);
            repaintEverything();   // the racks draw from a cached image: repaint them, not only us
            break;
        case cmd::editGroupsOn:
        {
            // suspend all groups (one click before a solo edit) / resume them
            bool anyOn = false;
            for (int g = 1; g <= Rack::maxEditGroups; ++g)
                anyOn = anyOn || (session->numRacksInEditGroup (g) > 0 && session->isEditGroupActive (g));
            for (int g = 1; g <= Rack::maxEditGroups; ++g)
                if (session->numRacksInEditGroup (g) > 0 && session->isEditGroupActive (g) == anyOn)
                    session->setEditGroupActive (g, ! anyOn);
            break;
        }
        default:                       return false;
    }

    commands.commandStatusChanged();
    return true;
}

} // namespace stagerack
