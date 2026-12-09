#include "PluginWindow.h"
#include "Theme.h"
#include "PluginThumbnail.h"
#include "TempoWindow.h"
#include "../Engine/Session.h"
#include "../Engine/AudioEngine.h"
#include "../Engine/Features.h"

namespace stagerack
{

static Session* barSession = nullptr;

void PluginWindow::setSession (Session* s) { barSession = s; }

//==============================================================================
/** The editor under a bar: TEMPO, SIDECHAIN (if the plugin has an aux input) and ON TOP. */
class PluginWindow::Content final : public juce::Component,
                                    private juce::ComponentListener,
                                    private juce::Timer
{
public:
    static constexpr int barHeight = 28;

    Content (PluginWindow& w, juce::AudioProcessorEditor* ed) : window (w), editor (ed)
    {
        addAndMakeVisible (*editor);
        editor->addComponentListener (this);

        for (auto* b : { &tempoBox, &scBox })
        {
            b->setJustificationType (juce::Justification::centredLeft);
            addChildComponent (*b);
        }

        tempoBox.setTooltip ("Tempo this plugin follows (synced delays, LFOs...). \"Rack\" = the tempo chosen for its rack.");
        tempoBox.onChange = [this] { tempoChosen(); };
        scBox.setTooltip ("Sidechain: the plugin's key input, from a device input or from another rack's output (after its fader). "
                          "Zero latency. Switching it on or off re-prepares the plugin: its rack may skip a few blocks.");
        scBox.onChange = [this] { sidechainChosen(); };

        onTop.setButtonText ("ON TOP");
        onTop.setClickingTogglesState (true);
        onTop.setTooltip ("Keep this window above all the others. It also stays open when you open another plugin.");
        onTop.onClick = [this] { window.setAlwaysOnTop (onTop.getToggleState()); };
        addAndMakeVisible (onTop);

        refresh();
        fitToEditor();
        startTimerHz (4);   // undo, snapshots, another window: keep the bar true
    }

    ~Content() override
    {
        editor->removeComponentListener (this);
        removeChildComponent (editor.get());
    }

    juce::AudioProcessorEditor& getEditor() noexcept   { return *editor; }
    bool isPinned() const noexcept                     { return onTop.getToggleState(); }
    void setPinned (bool on)                           { onTop.setToggleState (on, juce::dontSendNotification); window.setAlwaysOnTop (on); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::bg);
        g.setColour (theme::panel);
        g.fillRect (getLocalBounds().removeFromTop (barHeight));
        g.setColour (theme::outline);
        g.fillRect (0, barHeight - 1, getWidth(), 1);
    }

    void resized() override
    {
        auto bar = getLocalBounds().removeFromTop (barHeight).reduced (4, 3);
        onTop.setBounds (bar.removeFromRight (64));
        bar.removeFromRight (6);

        if (tempoBox.isVisible()) { tempoBox.setBounds (bar.removeFromLeft (juce::jmin (180, bar.getWidth() / 2))); bar.removeFromLeft (6); }
        if (scBox.isVisible())    scBox.setBounds (bar.removeFromLeft (juce::jmin (220, bar.getWidth())));

        if (layingOut)
            return;

        // a resizable editor follows the window; a fixed one stays its size, centred
        const juce::ScopedValueSetter<bool> svs (layingOut, true);
        auto area = getLocalBounds().withTrimmedTop (barHeight);

        if (window.isResizable())
            editor->setBounds (area);
        else
            editor->setTopLeftPosition (area.getX() + juce::jmax (0, (area.getWidth() - editor->getWidth()) / 2), area.getY());
    }

private:
    static constexpr int minWidth = 320;   // room for the bar

    void fitToEditor()
    {
        const juce::ScopedValueSetter<bool> svs (layingOut, true);
        setSize (juce::jmax (minWidth, editor->getWidth()), editor->getHeight() + barHeight);
        editor->setTopLeftPosition (juce::jmax (0, (getWidth() - editor->getWidth()) / 2), barHeight);
    }

    // the editor resized itself (its own size button, a page...): the window follows
    void componentMovedOrResized (juce::Component&, bool, bool wasResized) override
    {
        if (wasResized && ! layingOut)
            fitToEditor();
    }

    void timerCallback() override
    {
        if (! tempoBox.isPopupActive() && ! scBox.isPopupActive())
            refresh();
    }

    /** Rack and slot that hold this plugin now (slots move). */
    std::pair<Rack*, int> where() const
    {
        if (barSession == nullptr)
            return { nullptr, -1 };

        auto& engine = barSession->getEngine();
        for (int i = 0; i < engine.getNumRacks(); ++i)
            for (int k = 0; k < Rack::maxSlots; ++k)
                if (engine.getRack (i).getPlugin (k) == &window.plugin)
                    return { &engine.getRack (i), k };
        return { nullptr, -1 };
    }

    void refresh()
    {
        auto [rack, slot] = where();
        const bool tempoShown = rack != nullptr && features::has (features::tempo);
        const bool scShown = rack != nullptr && Rack::supportsSidechain (window.plugin);

        if (tempoShown)
        {
            auto& tempo = barSession->getEngine().tempo;
            juce::String sig;
            for (int t = 0; t < tempo.getNumTempos(); ++t)
                sig << tempo.getConfig (t).name << "|";
            sig << rack->tempoIndex.load();

            if (sig != tempoSignature)
            {
                tempoSignature = sig;
                tempoBox.clear (juce::dontSendNotification);
                const auto rt = rack->tempoIndex.load();
                tempoBox.addItem ("TEMPO: rack (" + TempoEngine::shortName (rt) + ")", 1);
                for (int t = 0; t < tempo.getNumTempos(); ++t)
                    tempoBox.addItem ("TEMPO: " + TempoEngine::shortName (t) + "  " + tempo.getConfig (t).name, t + 2);
            }

            const auto own = rack->getSlot (slot).tempo.load();
            tempoBox.setSelectedId (own < 0 ? 1 : own + 2, juce::dontSendNotification);
            tempoBox.setColour (juce::ComboBox::textColourId, own < 0 ? theme::textDim : tempoColour (own));
        }

        if (scShown)
        {
            const auto ch = barSession->getEngine().getDeviceChannels();
            juce::String sig;
            for (int c = 0; c < ch.ins.size(); ++c)
                sig << (ch.activeIns[c] ? ch.ins[c] : juce::String()) << "|";
            auto& engine = barSession->getEngine();
            for (int i = 0; i < engine.getNumRacks(); ++i)
                sig << engine.getRack (i).name << engine.getRack (i).getId() << "|";

            if (sig != scSignature)
            {
                scSignature = sig;
                fillSidechainBox (ch);
            }

            const auto& s = rack->getSlot (slot);
            const auto src = s.sidechain.load(), srcRack = s.sidechainRack.load();
            scBox.setSelectedId (srcRack >= 0 ? 3000 + srcRack : src < 0 ? 1 : (s.sidechainStereo.load() ? 2000 : 1000) + src, juce::dontSendNotification);
            if (src >= 0 && scBox.getSelectedId() == 0)
                scBox.setText ("SC: IN " + juce::String (src + 1) + " (not active)", juce::dontSendNotification);
            scBox.setColour (juce::ComboBox::textColourId, src < 0 && srcRack < 0 ? theme::textDim : theme::amber);
        }

        if (tempoShown != tempoBox.isVisible() || scShown != scBox.isVisible())
        {
            tempoBox.setVisible (tempoShown);
            scBox.setVisible (scShown);
            resized();
        }
    }

    void fillSidechainBox (const AudioEngine::DeviceChannels& ch)
    {
        scBox.clear (juce::dontSendNotification);
        scBox.addItem ("SIDECHAIN: off", 1);
        if (ch.activeIns.countNumberOfSetBits() > 0)
            scBox.addSectionHeading ("Device input");

        for (int c = 0; c < ch.ins.size(); ++c)
            if (ch.activeIns[c])
                scBox.addItem ("SC: IN " + juce::String (c + 1) + (ch.ins[c].isNotEmpty() ? "  " + ch.ins[c] : juce::String()), 1000 + c);

        for (int c = 0; c + 1 < ch.ins.size(); c += 2)
            if (ch.activeIns[c] && ch.activeIns[c + 1])
                scBox.addItem ("SC: IN " + juce::String (c + 1) + "-" + juce::String (c + 2) + " (stereo)", 2000 + c);

        // the key from another rack: its output (after its fader), from an earlier stage of the
        // same callback (no latency); racks that would make a loop are greyed out
        auto& engine = barSession->getEngine();
        auto [me, mySlot] = where();
        juce::ignoreUnused (mySlot);
        bool heading = false;

        for (int i = 0; i < engine.getNumRacks(); ++i)
        {
            auto& r = engine.getRack (i);
            if (r.isFolder || &r == me)
                continue;
            if (! heading) { scBox.addSectionHeading ("Output of a rack"); heading = true; }
            scBox.addItem (juce::String::fromUTF8 ("SC: \xe2\x97\x80 ") + juce::String (i + 1).paddedLeft ('0', 2) + "  " + r.name, 3000 + r.getId());
            scBox.setItemEnabled (3000 + r.getId(), me == nullptr || ! engine.wouldCreateCycle (*me, r.getId()));
        }
    }

    void tempoChosen()
    {
        auto [rack, slot] = where();
        if (rack == nullptr)
            return;
        const auto id = tempoBox.getSelectedId();
        rack->getSlot (slot).tempo = id <= 1 ? -1 : id - 2;
        barSession->markDirty();
        refresh();
    }

    void sidechainChosen()
    {
        auto [rack, slot] = where();
        const auto id = scBox.getSelectedId();
        if (rack == nullptr || id == 0)
            return;

        int channel = -1, sourceRack = -1;
        bool stereo = false;

        if (id >= 3000)      { sourceRack = id - 3000; stereo = true; }
        else if (id >= 2000) { channel = id - 2000; stereo = true; }
        else if (id >= 1000) { channel = id - 1000; }

        if (! barSession->getEngine().setSidechain (*rack, slot, channel, stereo, sourceRack))
            juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Sidechain",
                                                    sourceRack >= 0 ? juce::String ("That rack is fed by this one: it cannot be its key (it would make a loop).")
                                                                    : window.plugin.getName() + " did not accept a sidechain input.");

        barSession->getEngine().updateLatencyCompensation();
        barSession->markDirty();
        refresh();
    }

    PluginWindow& window;
    std::unique_ptr<juce::AudioProcessorEditor> editor;
    juce::ComboBox tempoBox, scBox;
    juce::TextButton onTop;
    juce::String tempoSignature, scSignature;
    bool layingOut = false;
};

//==============================================================================
juce::OwnedArray<PluginWindow>& PluginWindow::windows()
{
    static juce::OwnedArray<PluginWindow> list;
    return list;
}

PluginWindow::PluginWindow (juce::AudioPluginInstance& p, const juce::String& title, bool activate)
    : juce::DocumentWindow (title, theme::bg, juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton),
      plugin (p)
{
    setUsingNativeTitleBar (true);

    juce::AudioProcessorEditor* editor = nullptr;

    if (plugin.hasEditor())
        editor = plugin.createEditorAndMakeActive();

    if (editor == nullptr)
        editor = new juce::GenericAudioProcessorEditor (plugin);

    setResizable (editor->isResizable(), false);
    content = new Content (*this, editor);
    setContentOwned (content, true);

    const auto mouse = juce::Desktop::getMousePosition();
    setTopLeftPosition (mouse.x - getWidth() / 2, juce::jmax (40, mouse.y - 60));
    setVisible (true);
    toFront (activate);
    startTimer (800);   // first picture once the editor had time to draw, then every 2 s
}

PluginWindow::~PluginWindow()
{
    stopTimer();
    clearContentComponent();   // the editor goes before the plugin
}

bool PluginWindow::isPinned() const noexcept
{
    return content != nullptr && content->isPinned();
}

void PluginWindow::captureThumbnail()
{
    if (content != nullptr && isVisible() && ! isMinimised())
        PluginThumbnails::get().captureFrom (&plugin, content->getEditor());
}

void PluginWindow::timerCallback()
{
    captureThumbnail();
    startTimer (2000);
}

void PluginWindow::closeButtonPressed()
{
    captureThumbnail();   // the mini view keeps the latest settings
    windows().removeObject (this);
}

void PluginWindow::show (juce::AudioPluginInstance& p, const juce::String& title)
{
    for (auto* w : windows())
    {
        if (&w->plugin == &p)
        {
            w->toFront (true);
            return;
        }
    }

    // done with the last plugin: its window goes when the next one opens (ON TOP ones stay)
    if (closeOthers)
    {
        for (int i = windows().size(); --i >= 0;)
        {
            if (auto* w = windows()[i]; ! w->isPinned())
            {
                w->captureThumbnail();
                windows().remove (i);
            }
        }
    }

    // an invisible editor may exist for a pending mini-view capture: a plugin has one editor at a time
    PluginThumbnails::get().cancelOffscreen (&p);
    if (onEditorNeeded) onEditorNeeded (&p);   // embedded in the Rack window: give it back
    windows().add (new PluginWindow (p, title));
}

void PluginWindow::closeFor (juce::AudioPluginInstance* p)
{
    // called right before the plugin is deleted
    if (onEditorNeeded) onEditorNeeded (p);
    for (int i = windows().size(); --i >= 0;)
        if (&windows()[i]->plugin == p)
            windows().remove (i);

    PluginThumbnails::get().forget (p);
}

void PluginWindow::replace (juce::AudioPluginInstance* oldOne, juce::AudioPluginInstance* newOne)
{
    if (oldOne == nullptr || newOne == nullptr)
        return;

    if (onEditorNeeded) onEditorNeeded (oldOne);   // the Rack window picks the new one up by itself

    for (int i = windows().size(); --i >= 0;)
    {
        if (&windows()[i]->plugin != oldOne)
            continue;

        const auto pos = windows()[i]->getPosition();
        const auto title = windows()[i]->getName();
        const bool minimised = windows()[i]->isMinimised();
        const bool pinned = windows()[i]->isPinned();
        windows().remove (i);

        PluginThumbnails::get().cancelOffscreen (newOne);
        auto* w = windows().add (new PluginWindow (*newOne, title, false));
        w->setTopLeftPosition (pos);
        w->setMinimised (minimised);
        if (pinned)
            w->content->setPinned (true);
        return;
    }
}

void PluginWindow::closeWindowFor (const juce::AudioPluginInstance* p)
{
    for (int i = windows().size(); --i >= 0;)
        if (&windows()[i]->plugin == p)
            windows().remove (i);
}

bool PluginWindow::isOpenFor (const juce::AudioPluginInstance* p)
{
    for (auto* w : windows())
        if (&w->plugin == p)
            return true;
    return false;
}

void PluginWindow::closeAll()
{
    if (onEditorNeeded) onEditorNeeded (nullptr);
    windows().clear();
    PluginThumbnails::get().reset();
}

} // namespace stagerack
