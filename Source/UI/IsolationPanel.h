#pragma once

#include <JuceHeader.h>
#include "Theme.h"
#include "../Engine/Features.h"
#include "../Plugins/Sandbox/IsolationPolicy.h"

namespace stagerack
{

/** SETTINGS > Performance > PLUGIN ISOLATION. One component, self-contained (own timer, own
    storage through IsolationPolicy), hooked into the page with a single add + layout row. */
class IsolationPanel final : public juce::Component, private juce::Timer
{
public:
    using Policy = sandbox::IsolationPolicy;
    static constexpr int preferredHeight = 590;

    IsolationPanel()
    {
        auto lbl = [this] (juce::Label& l, const juce::String& t, bool bold = false)
        {
            l.setText (t, juce::dontSendNotification);
            l.setFont (theme::font (bold ? 13.0f : 12.0f, bold));
            l.setJustificationType (juce::Justification::topLeft);
            l.setMinimumHorizontalScale (1.0f);
            addAndMakeVisible (l);
        };

        lbl (title, "PLUGIN ISOLATION  (EXPERIMENTAL)", true);
        lbl (info, "A plugin that crashes takes only its own process down: the audio of every other rack keeps running "
                   "and the plugin comes back by itself with its settings. No added latency (the rack waits for the "
                   "plugin inside the same audio callback). Applies to plugins loaded from now on: reopen the session "
                   "to apply it to all of them. Costs CPU and about 80 MB of RAM for every isolated plugin. Measured: 12 De-Feedback "
                   "at buffer 32 run without late blocks; at buffer 16 many isolated plugins are NOT reliable (and under heavy "
                   "machine load some blocks pass dry): prefer \"Only the plugins below\" for the plugins that really crash.");
        lbl (offNote, "");
        lbl (modeLabel, "Isolate");
        lbl (actionLabel, "While its process is gone");
        lbl (limitLabel, "Restart limit");
        lbl (alwaysLabel, "Always isolated (one plugin name per line)");
        lbl (neverLabel, "Never isolated (one plugin name per line)");
        lbl (unstableLabel, "");
        lbl (eventsLabel, "Events (also in isolation.log in the app data folder)");
        offNote.setColour (juce::Label::textColourId, theme::amber);
        info.setColour (juce::Label::textColourId, theme::textDim);

        mode.addItem ("Off", 1);
        mode.addItem ("Only the plugins below and the unstable ones", 2);
        mode.addItem ("All plugins", 3);
        mode.onChange = [this] { apply(); };
        addAndMakeVisible (mode);

        action.addItem ("Pass the sound dry (bypass)", 1);
        action.addItem ("Silence", 2);
        action.onChange = [this] { apply(); };
        addAndMakeVisible (action);

        autoUnstable.setButtonText ("Isolate plugins that already crashed (in StageRack or in their process)");
        autoRestart.setButtonText ("Restart the plugin by itself");
        notify.setButtonText ("Log events and show them here");
        for (auto* b : { &autoUnstable, &autoRestart, &notify })
        {
            b->onClick = [this] { apply(); };
            addAndMakeVisible (*b);
        }

        for (int i = 1; i <= 20; ++i) maxRestarts.addItem (juce::String (i) + (i == 1 ? " restart" : " restarts"), i);
        for (int m : { 1, 5, 10, 30, 60, 240 }) window.addItem ("in " + juce::String (m) + " min", m);
        maxRestarts.onChange = [this] { apply(); };
        window.onChange = [this] { apply(); };
        addAndMakeVisible (maxRestarts);
        addAndMakeVisible (window);

        for (auto* e : { &always, &never })
        {
            e->setMultiLine (true, false);
            e->setReturnKeyStartsNewLine (true);
            e->setFont (theme::font (12.0f));
            e->setColour (juce::TextEditor::backgroundColourId, theme::well);
            e->setColour (juce::TextEditor::textColourId, theme::text);
            e->setColour (juce::TextEditor::outlineColourId, theme::outline);
            e->onFocusLost = [this] { apply(); };
            addAndMakeVisible (*e);
        }

        events.setMultiLine (true, false);
        events.setReadOnly (true);
        events.setFont (theme::font (11.0f));
        events.setColour (juce::TextEditor::backgroundColourId, theme::well);
        events.setColour (juce::TextEditor::textColourId, theme::textDim);
        events.setColour (juce::TextEditor::outlineColourId, theme::outline);
        addAndMakeVisible (events);

        forget.setButtonText ("Forget crashes");
        forget.onClick = [this]
        {
            for (auto& n : crashedNames()) Policy::forgetCrashes (n);
            refresh();
        };
        restartNow.setButtonText ("Restart now");
        restartNow.onClick = [] { Policy::restartAllFailed(); };
        openLog.setButtonText ("Show log");
        openLog.onClick = [] { Policy::logFile().revealToUser(); };
        for (auto* b : { &forget, &restartNow, &openLog })
            addAndMakeVisible (*b);

        load();
        startTimerHz (1);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (0, 0);
        auto row = [&r] (int h) { auto x = r.removeFromTop (h); r.removeFromTop (4); return x; };
        title.setBounds (row (24));
        info.setBounds (row (92));
        offNote.setBounds (row (20));
        auto m = row (28); modeLabel.setBounds (m.removeFromLeft (150)); mode.setBounds (m.removeFromLeft (360));
        auto a = row (28); actionLabel.setBounds (a.removeFromLeft (150)); action.setBounds (a.removeFromLeft (360));
        autoRestart.setBounds (row (26));
        auto l = row (28); limitLabel.setBounds (l.removeFromLeft (150)); maxRestarts.setBounds (l.removeFromLeft (150)); l.removeFromLeft (8); window.setBounds (l.removeFromLeft (130));
        autoUnstable.setBounds (row (26));
        auto u = row (26); unstableLabel.setBounds (u.removeFromLeft (u.getWidth() - 140)); forget.setBounds (u.removeFromLeft (130));
        notify.setBounds (row (26));
        r.removeFromTop (4);
        auto lists = r.removeFromTop (92);
        auto left = lists.removeFromLeft (lists.getWidth() / 2 - 6);
        lists.removeFromLeft (12);
        alwaysLabel.setBounds (left.removeFromTop (20)); always.setBounds (left);
        neverLabel.setBounds (lists.removeFromTop (20)); never.setBounds (lists);
        r.removeFromTop (8);
        auto e = row (20); eventsLabel.setBounds (e);
        events.setBounds (row (84));
        auto b = row (28); restartNow.setBounds (b.removeFromLeft (120)); b.removeFromLeft (8); openLog.setBounds (b.removeFromLeft (120));
    }

private:
    void load()
    {
        loading = true;
        const auto c = Policy::get();
        mode.setSelectedId ((int) c.mode + 1, juce::dontSendNotification);
        action.setSelectedId ((int) c.action + 1, juce::dontSendNotification);
        autoUnstable.setToggleState (c.autoUnstable, juce::dontSendNotification);
        autoRestart.setToggleState (c.autoRestart, juce::dontSendNotification);
        notify.setToggleState (c.notify, juce::dontSendNotification);
        maxRestarts.setSelectedId (c.maxRestarts, juce::dontSendNotification);
        window.setSelectedId (c.windowMinutes, juce::dontSendNotification);
        if (window.getSelectedId() == 0) window.setText ("in " + juce::String (c.windowMinutes) + " min", juce::dontSendNotification);
        always.setText (c.always.joinIntoString ("\n"), juce::dontSendNotification);
        never.setText (c.never.joinIntoString ("\n"), juce::dontSendNotification);
        loading = false;
        refresh();
    }

    void apply()
    {
        if (loading)
            return;

        auto c = Policy::get();
        c.mode = (Policy::Mode) juce::jmax (0, mode.getSelectedId() - 1);
        c.action = (Policy::CrashAction) juce::jmax (0, action.getSelectedId() - 1);
        c.autoUnstable = autoUnstable.getToggleState();
        c.autoRestart = autoRestart.getToggleState();
        c.notify = notify.getToggleState();
        if (maxRestarts.getSelectedId() > 0) c.maxRestarts = maxRestarts.getSelectedId();
        if (window.getSelectedId() > 0)      c.windowMinutes = window.getSelectedId();
        c.always = juce::StringArray::fromLines (always.getText());
        c.never = juce::StringArray::fromLines (never.getText());
        for (auto* a : { &c.always, &c.never })
        {
            a->trim();
            a->removeEmptyStrings();
            a->removeDuplicates (true);
        }

        const bool wasOn = Policy::get().mode != Policy::Mode::off;
        Policy::set (c);
        (void) wasOn;
        refresh();
    }

    static juce::StringArray crashedNames() { return Policy::crashedPlugins(); }

    void refresh()
    {
        const bool on = features::has (features::isolation);
        offNote.setText (on ? juce::String() : "Off: switch on \"Plugin isolation\" in SETTINGS > Features first.", juce::dontSendNotification);
        for (auto* c : std::initializer_list<juce::Component*> { &mode, &action, &autoUnstable, &autoRestart, &maxRestarts, &window, &notify, &always, &never, &forget, &restartNow })
            c->setEnabled (on);

        juce::String ul;
        const auto crashed = crashedNames();
        ul = crashed.isEmpty() ? "Unstable plugins: none so far" : "Unstable (crashed before): " + crashed.joinIntoString (", ");
        unstableLabel.setText (ul, juce::dontSendNotification);

        auto text = Policy::recentEvents();
        text.removeEmptyStrings();
        const auto joined = text.isEmpty() ? juce::String ("No events yet.") : text.joinIntoString ("\n");
        if (events.getText() != joined)
        {
            events.setText (joined, juce::dontSendNotification);
            events.moveCaretToEnd();
        }
    }

    void timerCallback() override
    {
        if (! isShowing())
            return;
        refresh();
    }

    bool loading = false;
    juce::Label title, info, offNote, modeLabel, actionLabel, limitLabel, alwaysLabel, neverLabel, unstableLabel, eventsLabel;
    juce::ComboBox mode, action, maxRestarts, window;
    juce::ToggleButton autoUnstable, autoRestart, notify;
    juce::TextEditor always, never, events;
    juce::TextButton forget, restartNow, openLog;
};

} // namespace stagerack
