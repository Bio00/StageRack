#include "RackWindow.h"
#include "EditController.h"
#include "PluginBrowser.h"
#include "PluginWindow.h"
#include "PluginThumbnail.h"
#include "Theme.h"
#include "../Plugins/PluginManager.h"
#include "../Plugins/Sandbox/SandboxedPlugin.h"

namespace stagerack
{

namespace
{
    juce::String dbText (float db)
    {
        if (db <= -59.95f) return juce::String::fromUTF8 ("-\xe2\x88\x9e");
        return (db > 0.04f ? "+" : "") + juce::String (db, 1);
    }

    juce::String busLetter (int k)   { return juce::String::charToString ((juce::juce_wchar) ('A' + k - 1)); }

    juce::String inputText (AudioEngine& engine, Rack& r)
    {
        if (auto src = r.inputRackId.load(); src >= 0)
            if (auto* o = engine.findRack (src))
                return juce::String::fromUTF8 ("\xe2\x97\x80 ") + o->name;

        if (r.busIndex.load() > 0 && engine.isRoutingActive())
            return "BUS " + busLetter (r.busIndex.load());

        const int ch = r.inputChannel.load();
        if (ch < 0) return "IN none";
        return r.stereoInput.load() ? "IN " + juce::String (ch + 1) + "-" + juce::String (ch + 2) : "IN " + juce::String (ch + 1);
    }

    juce::String outputText (AudioEngine& engine, Rack& r)
    {
        juce::String t;

        if (r.outputBus.load() > 0 && engine.isRoutingActive())
            t = juce::String::fromUTF8 ("\xe2\x96\xb6 BUS ") + busLetter (r.outputBus.load());
        else if (const int ch = r.outputChannel.load(); ch < 0)
            t = "OUT none";
        else
            t = r.stereoOutput.load() ? "OUT " + juce::String (ch + 1) + "-" + juce::String (ch + 2) : "OUT " + juce::String (ch + 1);

        int extra = 0;
        for (auto& e : r.extraOutputs)
            extra += e.load() != 0 ? 1 : 0;

        return extra > 0 ? t + " +" + juce::String (extra) : t;
    }

    // the colour a button lights up with: kept as a role, so a theme change can colour it again
    enum Role { roleAccent, roleGreen, roleRed, roleAmber };

    juce::Colour roleColour (int role)
    {
        switch (role)
        {
            case roleGreen: return theme::green;
            case roleRed:   return theme::red;
            case roleAmber: return theme::amber;
            default:        return theme::accent;
        }
    }

    void applyStyle (juce::TextButton& b)
    {
        b.setColour (juce::TextButton::buttonColourId, theme::slot);
        b.setColour (juce::TextButton::buttonOnColourId, roleColour (b.getProperties().getWithDefault ("liveRole", 0)));
        b.setColour (juce::TextButton::textColourOffId, theme::textDim);
        b.setColour (juce::TextButton::textColourOnId, juce::Colours::black);
    }

    void styleButton (juce::TextButton& b, Role role)
    {
        b.getProperties().set ("liveRole", (int) role);
        applyStyle (b);
    }

    void restyleAll (juce::Component& c)
    {
        if (auto* b = dynamic_cast<juce::TextButton*> (&c); b != nullptr && b->getProperties().contains ("liveRole"))
            applyStyle (*b);
        for (auto* child : c.getChildren())
            restyleAll (*child);
    }

    //==============================================================================
// The same linking as the rack strips without modifier keys: the racks of an active edit group follow.
static void setLevelLinked (EditController& edit, Rack& r, std::atomic<float> Rack::* level, float db, float lo, float hi)
{
    const auto delta = db - (r.*level).load();
    r.*level = db;

    for (auto* other : edit.linkedRacks (r, {}))   // relative: group members keep their offsets
        other->*level = juce::jlimit (lo, hi, (other->*level).load() + delta);
}

static void toggleLinked (EditController& edit, Rack& r, std::atomic<bool> Rack::* flag)
{
    const bool state = ! (r.*flag).load();
    r.*flag = state;

    for (auto* other : edit.linkedRacks (r, {}))
        other->*flag = state;
}

static void toggleSlotLinked (EditController& edit, Rack& r, int slot)
{
    const bool state = ! r.getSlot (slot).bypassed.load();
    r.getSlot (slot).bypassed = state;

    for (auto& [other, n] : edit.linkedSlots (r, slot, {}, EditController::Link::plugin))
        other->getSlot (n).bypassed = state;
}

/** Empty and not holding a plugin left out because it crashed while loading. */
static int firstFreeSlot (Rack& r)
{
    for (int n = 0; n < Rack::maxSlots; ++n)
        if (r.getPlugin (n) == nullptr && ! r.getSlot (n).heldPlugin.isValid())
            return n;

    return -1;
}

//==============================================================================
    /** Tap, double tap, long press (or right click): no hover, no modifier keys. */
    struct TouchArea : juce::Component, private juce::Timer
    {
        std::function<void()> onTap, onDoubleTap, onLongPress;

        void mouseDown (const juce::MouseEvent& e) override
        {
            longFired = false;

            if (e.mods.isPopupMenu())
            {
                longFired = true;
                if (onLongPress) onLongPress();
                return;
            }

            if (onLongPress)
                startTimer (450);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (e.getDistanceFromDragStart() > 8)
                stopTimer();
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            stopTimer();

            if (longFired || e.getDistanceFromDragStart() > 8)
                return;

            if (e.getNumberOfClicks() >= 2 && onDoubleTap)
                onDoubleTap();
            else if (onTap)
                onTap();
        }

        void timerCallback() override
        {
            stopTimer();
            longFired = true;
            if (onLongPress) onLongPress();
        }

        bool longFired = false;
    };

    //==============================================================================
    /** Gain knob or fader: relative vertical drag (never jumps under the finger), double tap = 0 dB. */
    struct LevelControl : juce::Component
    {
        enum Style { knob, fader };

        LevelControl (Style s, float lo, float hi, float centre) : style (s), range (lo, hi)
        {
            if (centre > lo && centre < hi)
                range.setSkewForCentre (centre);
        }

        std::function<float()> get;
        std::function<void (float)> set;
        std::function<void()> onTouch, onEnd;
        juce::Colour colour = theme::accent;
        juce::String label;
        bool dragging = false;

        float norm() const   { return get ? range.convertTo0to1 (juce::jlimit (range.start, range.end, get())) : 0.0f; }
        void setNorm (float n)
        {
            if (set) set (juce::jlimit (range.start, range.end, range.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, n))));
            refresh();
        }

        void refresh()
        {
            const auto v = get ? get() : 0.0f;
            if (v != shown) { shown = v; repaint(); }
        }

        void mouseDown (const juce::MouseEvent&) override
        {
            dragging = true;
            startNorm = norm();
            if (onTouch) onTouch();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            const float pixels = style == fader ? juce::jmax (80.0f, (float) getHeight() - 30.0f) : 180.0f;
            const float fine = e.mods.isShiftDown() || e.mods.isCommandDown() ? 0.2f : 1.0f;
            setNorm (startNorm - fine * (float) e.getDistanceFromDragStartY() / pixels);
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            dragging = false;
            if (onEnd) onEnd();
        }

        void mouseDoubleClick (const juce::MouseEvent&) override
        {
            if (set) set (juce::jlimit (range.start, range.end, 0.0f));
            refresh();
            if (onEnd) onEnd();
        }

        void paint (juce::Graphics& g) override
        {
            const auto n = norm();
            auto r = getLocalBounds().toFloat();
            const auto text = dbText (get ? get() : 0.0f);

            if (style == knob)
            {
                auto textArea = r.removeFromBottom (16.0f);
                const auto d = juce::jmin (r.getWidth(), r.getHeight()) - 6.0f;
                auto k = r.withSizeKeepingCentre (d, d);
                const float a0 = juce::MathConstants<float>::pi * 1.25f, a1 = juce::MathConstants<float>::pi * 2.75f;
                const auto zero = range.convertTo0to1 (juce::jlimit (range.start, range.end, 0.0f));

                juce::Path track, fill;
                track.addCentredArc (k.getCentreX(), k.getCentreY(), d * 0.5f - 3.0f, d * 0.5f - 3.0f, 0.0f, a0, a1, true);
                g.setColour (theme::well);
                g.strokePath (track, juce::PathStrokeType (5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

                const auto from = a0 + (a1 - a0) * juce::jmin (zero, n), to = a0 + (a1 - a0) * juce::jmax (zero, n);
                fill.addCentredArc (k.getCentreX(), k.getCentreY(), d * 0.5f - 3.0f, d * 0.5f - 3.0f, 0.0f, from, juce::jmax (from + 0.02f, to), true);
                g.setColour (colour);
                g.strokePath (fill, juce::PathStrokeType (5.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

                const auto ang = a0 + (a1 - a0) * n;
                const auto c = k.getCentre();
                g.setColour (dragging ? theme::text : theme::textDim);
                g.drawLine ({ c, c.getPointOnCircumference (d * 0.5f - 9.0f, ang) }, 2.5f);

                g.setColour (theme::text);
                g.setFont (theme::font (12.0f, true));
                g.drawText (text, textArea, juce::Justification::centred);
                return;
            }

            // fader: groove, 0 dB mark, colour fill up to the cap
            auto textArea = r.removeFromBottom (18.0f);
            r = r.reduced (0.0f, 12.0f);
            auto groove = r.withSizeKeepingCentre (6.0f, r.getHeight());
            g.setColour (theme::well);
            g.fillRoundedRectangle (groove, 3.0f);

            const auto zeroY = r.getBottom() - r.getHeight() * range.convertTo0to1 (juce::jlimit (range.start, range.end, 0.0f));
            g.setColour (theme::textDim.withAlpha (0.6f));
            g.drawLine (r.getX() + 4.0f, zeroY, r.getRight() - 4.0f, zeroY, 1.0f);

            const auto capY = r.getBottom() - r.getHeight() * n;
            g.setColour (colour.withAlpha (0.85f));
            g.fillRoundedRectangle (groove.withTop (capY), 3.0f);

            auto cap = juce::Rectangle<float> (juce::jmin (r.getWidth() - 4.0f, 44.0f), 26.0f).withCentre ({ r.getCentreX(), capY });
            g.setColour (dragging ? theme::text : theme::slotHover);
            g.fillRoundedRectangle (cap, 4.0f);
            g.setColour (theme::outline);
            g.drawRoundedRectangle (cap, 4.0f, 1.0f);
            g.setColour (dragging ? theme::bg : theme::text);
            g.drawLine (cap.getX() + 5.0f, cap.getCentreY(), cap.getRight() - 5.0f, cap.getCentreY(), 2.0f);

            g.setColour (theme::text);
            g.setFont (theme::font (13.0f, true));
            g.drawText (text, textArea, juce::Justification::centred);
        }

        Style style;
        juce::NormalisableRange<float> range;
        float startNorm = 0.0f, shown = -1000.0f;
    };

    void drawMeterPair (juce::Graphics& g, juce::Rectangle<float> r, const float* level, bool stereo)
    {
        if (! stereo)
        {
            theme::drawMeter (g, r, level[0]);
            return;
        }
        const auto w = (r.getWidth() - 1.0f) * 0.5f;
        theme::drawMeter (g, r.withWidth (w), level[0]);
        theme::drawMeter (g, r.withTrimmedLeft (w + 1.0f), level[1]);
    }

    int meterKey (float level)   { return level <= 0.001f ? -1 : juce::roundToInt (2.0f * juce::Decibels::gainToDecibels (level, -60.0f)); }
}

//==============================================================================
/** Touch & Slide (SuperRack): one big control for whatever was touched last. */
struct RackView::SlideTarget
{
    std::function<float()> get;
    std::function<void (float)> set;
    std::function<juce::String()> name, text;
    std::function<void (bool)> gesture;
    const void* owner = nullptr;   // the plugin whose parameter it is (unbound when it goes)
};

namespace
{
    struct SlidePanel : juce::Component
    {
        RackView::SlideTarget target;
        bool dragging = false;
        float startValue = 0.0f;
        juce::String shownText, shownName;

        bool bound() const   { return target.get != nullptr; }

        void update()
        {
            const auto t = bound() ? target.text() : juce::String(), n = bound() ? target.name() : juce::String();
            if (t != shownText || n != shownName) { shownText = t; shownName = n; repaint(); }
        }

        juce::Rectangle<float> track() const
        {
            return getLocalBounds().toFloat().reduced (10.0f).withTrimmedTop (64.0f).withTrimmedBottom (54.0f);
        }

        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat().reduced (2.0f);
            g.setColour (theme::panel);
            g.fillRoundedRectangle (r, 6.0f);

            g.setColour (theme::textDim);
            g.setFont (theme::font (10.0f, true));
            g.drawText ("TOUCH & SLIDE", r.removeFromTop (22.0f), juce::Justification::centred);

            g.setColour (bound() ? theme::text : theme::textDim);
            g.setFont (theme::font (17.0f, true));
            g.drawFittedText (bound() ? shownText : juce::String ("-"), r.removeFromTop (36.0f).toNearestInt(), juce::Justification::centred, 2);

            auto t = track();
            g.setColour (theme::well);
            g.fillRoundedRectangle (t, 8.0f);

            if (bound())
            {
                const auto v = juce::jlimit (0.0f, 1.0f, target.get());
                g.setColour (theme::accent.withAlpha (dragging ? 0.9f : 0.6f));
                g.fillRoundedRectangle (t.withTop (t.getBottom() - t.getHeight() * v), 8.0f);
            }

            g.setColour (theme::outline);
            g.drawRoundedRectangle (t, 8.0f, 1.0f);

            g.setColour (theme::textDim);
            g.setFont (theme::font (12.0f, true));
            g.drawFittedText (bound() ? shownName : juce::String ("touch a control"), getLocalBounds().reduced (6).removeFromBottom (48),
                              juce::Justification::centred, 3);
        }

        void mouseDown (const juce::MouseEvent&) override
        {
            if (! bound()) return;
            dragging = true;
            startValue = target.get();
            if (target.gesture) target.gesture (true);
            repaint();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (! dragging) return;
            const float fine = e.mods.isShiftDown() || e.mods.isCommandDown() ? 0.2f : 1.0f;
            target.set (juce::jlimit (0.0f, 1.0f, startValue - fine * (float) e.getDistanceFromDragStartY() / juce::jmax (60.0f, track().getHeight())));
            update();
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (! dragging) return;
            dragging = false;
            if (target.gesture) target.gesture (false);
            repaint();
        }
    };

    //==============================================================================
    /** Hosts a plugin's own editor inside the Rack view (one editor per plugin: a floating window
        for the same plugin takes it back, see PluginWindow::onEditorNeeded).
        No scrolling: a plugin editor is a native view and is NOT clipped by JUCE, so a big one in a
        viewport drew over the OUTPUT section (Pro-Q). A resizable editor is fitted to the room;
        a fixed one asks for more room (onOverflow) and, if it still doesn't fit, goes over the
        other sections (within `spill`), centred on its own area (user request 2026-11-23). */
    struct EditorHost : juce::Component, juce::AudioProcessorListener, juce::ComponentListener
    {
        EditorHost()
        {
            addAndMakeVisible (holder);
            holder.setInterceptsMouseClicks (false, true);

            for (auto* b : { &actionButton, &secondButton })
            {
                addChildComponent (b);
                styleButton (*b, roleAccent);
            }
        }

        ~EditorHost() override   { release(); }

        juce::AudioPluginInstance* plugin = nullptr;
        bool embedded = false;
        std::unique_ptr<juce::AudioProcessorEditor> editor;
        juce::Component holder;
        std::function<void (juce::Point<int>)> onOverflow;   // how much the editor doesn't fit
        juce::Point<int> overflow;
        juce::Rectangle<int> spill;          // where a big editor may go, in our coordinates (whole view)
        bool fitting = false;
        juce::String message;
        juce::TextButton actionButton, secondButton;
        std::atomic<int> gestureParam { -1 };

        /** Shows p (nullptr = nothing); the editor is created only if p has no floating window. */
        void show (juce::AudioPluginInstance* p)
        {
            const bool floating = p != nullptr && PluginWindow::isOpenFor (p);

            const bool wantEmbedded = p != nullptr && ! floating && ! sandbox::SandboxedPlugin::isSandboxed (p);
            if (p == plugin && wantEmbedded == embedded)
                return;   // nothing changed

            release();
            plugin = p;

            if (p != nullptr && ! floating && ! sandbox::SandboxedPlugin::isSandboxed (p))
            {
                PluginThumbnails::get().cancelOffscreen (p);
                juce::AudioProcessorEditor* ed = p->hasEditor() ? p->createEditorAndMakeActive() : nullptr;
                if (ed == nullptr)
                    ed = new juce::GenericAudioProcessorEditor (*p);

                editor.reset (ed);
                holder.addAndMakeVisible (ed);
                ed->addComponentListener (this);
                p->addListener (this);
                embedded = true;
            }

            resized();
            repaint();
        }

        void release()
        {
            if (plugin != nullptr && embedded)
                plugin->removeListener (this);

            if (editor != nullptr)
            {
                if (editor->isShowing() && plugin != nullptr)
                    PluginThumbnails::get().captureFrom (plugin, *editor);   // the mini view keeps the latest look
                editor->removeComponentListener (this);
                editor.reset();
            }

            embedded = false;
            plugin = nullptr;
            gestureParam = -1;
            setOverflow ({});
        }

        void setOverflow (juce::Point<int> o)
        {
            if (o != overflow)
            {
                overflow = o;
                if (onOverflow) onOverflow (o);
            }
        }

        void componentMovedOrResized (juce::Component&, bool, bool wasResized) override
        {
            if (wasResized)
                layoutEditor();
        }

        void layoutEditor()
        {
            if (editor == nullptr || fitting || getWidth() <= 0)
                return;

            const auto w = holder.getWidth(), h = holder.getHeight();
            int ew = editor->getWidth(), eh = editor->getHeight();

            // too big and resizable (Pro-Q...): fit it, keeping its proportions
            if ((ew > w || eh > h) && editor->isResizable())
            {
                const juce::ScopedValueSetter<bool> guard (fitting, true);
                const auto scale = juce::jmin ((double) w / ew, (double) h / eh);
                auto fw = (int) (ew * scale), fh = (int) (eh * scale);
                if (auto* c = editor->getConstrainer())
                {
                    fw = juce::jmax (fw, c->getMinimumWidth());
                    fh = juce::jmax (fh, c->getMinimumHeight());
                }
                editor->setSize (fw, fh);
                ew = editor->getWidth();
                eh = editor->getHeight();
            }

            // centred on our area; a bigger one spreads over the sections around, inside `spill`
            auto pos = juce::Point<int> ((w - ew) / 2, (h - eh) / 2);
            if (! spill.isEmpty() && (ew > w || eh > h))
            {
                pos.x = juce::jlimit (spill.getX(), juce::jmax (spill.getX(), spill.getRight() - ew), pos.x);
                pos.y = juce::jlimit (spill.getY(), juce::jmax (spill.getY(), spill.getBottom() - eh), pos.y);
            }
            editor->setTopLeftPosition (pos);
            setOverflow ({ juce::jmax (0, ew - w), juce::jmax (0, eh - h) });
        }

        /** A plugin editor is a native view: it draws over any JUCE component in the window (dialogs,
            the plugin browser). Hidden while one of those is up. */
        bool hiddenForModal = false;
        void setHiddenForModal (bool h)
        {
            if (h != hiddenForModal) { hiddenForModal = h; resized(); repaint(); }
        }

        void resized() override
        {
            holder.setBounds (getLocalBounds());
            holder.setVisible (editor != nullptr && ! hiddenForModal);
            layoutEditor();

            auto c = getLocalBounds().withSizeKeepingCentre (juce::jmin (getWidth() - 20, 300), 56).translated (0, 30);
            actionButton.setBounds (c);
            secondButton.setBounds (c.translated (0, 66));
        }

        void paint (juce::Graphics& g) override
        {
            g.setColour (theme::meterBg);
            g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);

            if (editor == nullptr && message.isNotEmpty())
            {
                g.setColour (theme::textDim);
                g.setFont (theme::font (16.0f, true));
                g.drawFittedText (message, getLocalBounds().reduced (20).withTrimmedBottom (getHeight() / 2 - 10).withTrimmedTop (getHeight() / 4),
                                  juce::Justification::centredBottom, 3);
            }
        }

        // AudioProcessorListener: a knob grabbed in the plugin editor -> Touch & Slide (any thread)
        void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
        void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
        void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override   { gestureParam = index; }
    };

    //==============================================================================
    void drawChevron (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour c)
    {
        const auto w = juce::jmin (10.0f, r.getWidth() * 0.6f), h = w * 0.55f;
        const auto ctr = r.getCentre();
        juce::Path p;
        p.startNewSubPath (ctr.x - w * 0.5f, ctr.y - h * 0.5f);
        p.lineTo (ctr.x, ctr.y + h * 0.5f);
        p.lineTo (ctr.x + w * 0.5f, ctr.y - h * 0.5f);
        g.setColour (c);
        g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void drawCaption (juce::Graphics& g, juce::Rectangle<int> r, const juce::String& text)
    {
        g.setColour (theme::textDim);
        g.setFont (theme::font (11.0f, true));
        g.drawText (text, r, juce::Justification::centred);
    }

    void drawBox (juce::Graphics& g, juce::Rectangle<int> r, const juce::String& text)
    {
        auto b = r.toFloat().reduced (0.5f);
        g.setColour (theme::well);
        g.fillRoundedRectangle (b, 4.0f);
        g.setColour (theme::outline);
        g.drawRoundedRectangle (b, 4.0f, 1.0f);
        g.setColour (theme::text);
        g.setFont (theme::font (13.0f, true));
        g.drawFittedText (text, r.reduced (4, 1), juce::Justification::centred, 1, 0.7f);
    }

    /** A gain control touched: it goes to Touch & Slide. */
    void bindLevel (RackView& view, LevelControl& c, const juce::String& what)
    {
        auto safe = juce::Component::SafePointer<LevelControl> (&c);
        view.bindSlide ([safe] { return safe != nullptr ? safe->norm() : 0.0f; },
                        [safe] (float n) { if (safe != nullptr) safe->setNorm (n); },
                        [&view, safe, what]
                        {
                            auto* r = safe != nullptr ? view.rack() : nullptr;
                            return r != nullptr ? r->name + "\n" + what : juce::String();
                        },
                        [safe] { return safe != nullptr ? dbText (safe->get()) + " dB" : juce::String(); },
                        [&view] (bool starting) { if (! starting) view.session.markDirty(); });
    }

    //==============================================================================
    /** One plugin slot as a SuperRack card: name bar with ▾ (menu), IN (plugin on), the plugin's
        output meter, a picture of its editor filling the card, latency and CPU. Empty = ADD PLUGIN. */
    struct PluginCard : TouchArea
    {
        PluginCard (RackView& v, int n) : view (v), index (n)
        {
            addChildComponent (inButton);
            styleButton (inButton, roleAccent);
            inButton.setClickingTogglesState (false);
            inButton.setTooltip ("Plugin on (lit) / bypassed");
            inButton.onClick = [this]
            {
                if (auto* r = view.rack(); r != nullptr && r->getPlugin (index) != nullptr)
                {
                    toggleSlotLinked (view.edit, *r, index);
                    view.session.markDirty();
                    refresh (true);
                }
            };

            onTap = [this]
            {
                auto* r = view.rack();
                if (r == nullptr) return;

                if (chevronArea.toFloat().contains (downAt))
                    view.showSlotMenu (*r, index, *this);
                else if (r->getPlugin (index) != nullptr)
                    view.showRack (r->getId(), index);
                else if (r->getSlot (index).heldPlugin.isValid())
                    view.showSlotMenu (*r, index, *this);
                else
                    view.openInsertBrowser (*r, index, *this);
            };
            onLongPress = [this] { if (auto* r = view.rack()) view.showSlotMenu (*r, index, *this); };
        }

        RackView& view;
        const int index;
        juce::TextButton inButton { "IN" };
        juce::Rectangle<int> headerArea, chevronArea, meterArea, pictureArea, footerArea;
        juce::String shownKey, cpuText;
        const juce::AudioPluginInstance* requested = nullptr;   // offscreen picture asked once per plugin
        juce::Point<float> downAt;
        int tick = 0;
        float level[2] {};
        int shownMeter[2] { -2, -2 };

        void mouseDown (const juce::MouseEvent& e) override
        {
            downAt = e.position;
            TouchArea::mouseDown (e);
        }

        void refresh (bool force = false)
        {
            auto* r = view.rack();
            auto* p = r != nullptr ? r->getPlugin (index) : nullptr;
            juce::String key;

            if (p != nullptr)
            {
                auto& s = r->getSlot (index);
                const auto entry = PluginThumbnails::get().find (p);

                if (! entry.image.isValid() && requested != p && ! sandbox::SandboxedPlugin::isSandboxed (p) && ! PluginWindow::isOpenFor (p))
                {
                    requested = p;
                    PluginThumbnails::get().requestOffscreen (*p);   // first picture of the editor
                }

                if (force || ++tick % 6 == 0)   // CPU at 5 Hz
                {
                    const auto ms = s.cpuMs.load();
                    cpuText = ms >= 0.005f ? juce::String (ms, 2) + " ms" : juce::String();
                }

                key << p->getName() << '|' << (int) s.bypassed.load() << '|' << entry.version << '|'
                    << p->getLatencySamples() << '|' << cpuText << '|' << (int) sandbox::SandboxedPlugin::isSandboxed (p);
                inButton.setToggleState (! s.bypassed.load(), juce::dontSendNotification);

                // the plugin's output (decayed peaks, measured while this rack is shown)
                auto finite = [] (float v) { return std::isfinite (v) ? juce::jmin (v, 4.0f) : 4.0f; };
                for (int c = 0; c < 2; ++c)
                    level[c] = juce::jmax (finite (s.outMeter[c].readAndReset()), finite (level[c] * 0.82f));
            }
            else
                level[0] = level[1] = 0.0f;

            if (p == nullptr && r != nullptr)
                key << Session::heldPluginName (*r, index);

            key << (view.selectedSlot == index && p != nullptr ? "|sel" : "") << (RackView::locked ? "|lock" : "");
            inButton.setVisible (p != nullptr);

            if (force || key != shownKey)
            {
                shownKey = key;
                repaint();
            }

            const int k[2] = { meterKey (level[0]), meterKey (level[1]) };
            if (k[0] != shownMeter[0] || k[1] != shownMeter[1])
            {
                shownMeter[0] = k[0]; shownMeter[1] = k[1];
                repaint (meterArea);
            }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (4, 3);
            headerArea = r.removeFromTop (juce::jlimit (16, 20, getHeight() / 4));
            chevronArea = headerArea.withLeft (headerArea.getRight() - 26).expanded (4, 3);
            footerArea = getHeight() >= 60 ? r.removeFromBottom (12) : juce::Rectangle<int>();
            r.removeFromTop (3);
            r.removeFromBottom (1);

            // IN | meter | picture (SuperRack's slot)
            const int inW = juce::jlimit (26, 36, r.getHeight());
            inButton.setBounds (r.removeFromLeft (inW).withSizeKeepingCentre (inW, juce::jmin (r.getHeight(), 36)));
            r.removeFromLeft (3);
            meterArea = r.removeFromLeft (9);
            r.removeFromLeft (3);
            pictureArea = r;
        }

        /** The picture fills the card (cropped at the sides or top/bottom, never squeezed). */
        void paint (juce::Graphics& g) override
        {
            auto* r = view.rack();
            auto* p = r != nullptr ? r->getPlugin (index) : nullptr;
            auto b = getLocalBounds().toFloat().reduced (1.0f);

            if (p == nullptr)
            {
                g.setColour (theme::meterBg);
                g.fillRoundedRectangle (b, 4.0f);
                g.setColour (theme::outline);
                g.drawRoundedRectangle (b, 4.0f, 1.0f);

                if (r != nullptr && r->getSlot (index).heldPlugin.isValid())
                {
                    g.setColour (theme::amber);
                    g.drawRoundedRectangle (b, 4.0f, 1.0f);
                    g.setFont (theme::font (13.0f, true));
                    g.drawFittedText (Session::heldPluginName (*r, index) + "  -  NOT LOADED",
                                      getLocalBounds().reduced (8, 4), juce::Justification::centred, 2, 0.7f);
                    return;
                }

                const auto c = theme::textDim.withAlpha (RackView::locked ? 0.3f : 0.9f);
                g.setColour (c);
                g.setFont (theme::font (13.0f, true));
                g.drawText (RackView::locked ? "EMPTY" : "ADD PLUGIN", headerArea.withTrimmedLeft (4), juce::Justification::centredLeft);
                if (! RackView::locked)
                    drawChevron (g, chevronArea.toFloat().reduced (4.0f, 3.0f), c);
                return;
            }

            const auto& s = r->getSlot (index);
            const bool bypassed = s.bypassed.load();
            const bool selected = view.selectedSlot == index;

            g.setColour (theme::panel);
            g.fillRoundedRectangle (b, 4.0f);

            // name bar (SuperRack: grey strip with the short name and ▾)
            auto bar = headerArea.toFloat().expanded (3.0f, 2.0f).withTrimmedTop (-1.0f);
            g.setColour (selected ? theme::panelLight : theme::slot);
            g.fillRoundedRectangle (bar, 3.0f);
            g.setColour (bypassed ? theme::textDim : theme::text);
            g.setFont (theme::font (13.0f, true));
            g.drawFittedText (p->getName(), headerArea.withTrimmedLeft (3).withTrimmedRight (chevronArea.getWidth() - 6),
                              juce::Justification::centredLeft, 1, 0.75f);
            drawChevron (g, chevronArea.toFloat().reduced (4.0f, 3.0f), theme::textDim);

            drawMeterPair (g, meterArea.toFloat(), level, true);

            // picture of the editor, or a card with the name in the rack's colour
            auto pic = pictureArea.toFloat();
            const auto entry = PluginThumbnails::get().find (p);
            const bool hasPicture = entry.image.isValid() && ! PluginThumbnails::looksBlank (entry.image);

            if (hasPicture)
                PluginThumbnails::drawCover (g, entry.image, pic, bypassed ? 0.35f : 1.0f);
            else
            {
                const auto base = theme::tinted (theme::slot, r->colour, 0.45f);
                g.setGradientFill (juce::ColourGradient (base.brighter (0.15f), pic.getX(), pic.getY(),
                                                         base.darker (0.35f), pic.getX(), pic.getBottom(), false));
                g.fillRoundedRectangle (pic, 3.0f);

                auto t = pic.reduced (5.0f, 2.0f);
                const auto maker = p->getPluginDescription().manufacturerName;
                const bool showMaker = maker.isNotEmpty() && t.getHeight() >= 34.0f;
                auto makerArea = showMaker ? t.removeFromBottom (12.0f) : juce::Rectangle<float>();

                g.setColour ((bypassed ? theme::textDim : theme::text).withAlpha (0.95f));
                g.setFont (theme::font (juce::jlimit (12.0f, 20.0f, t.getHeight() * 0.42f), true));
                g.drawFittedText (p->getName(), t.toNearestInt(), juce::Justification::centred, 2, 0.7f);

                if (showMaker)
                {
                    g.setColour (theme::textDim);
                    g.setFont (theme::font (10.0f, true));
                    g.drawFittedText (maker, makerArea.toNearestInt(), juce::Justification::centred, 1, 0.8f);
                }
            }

            // LTNC, ISO, CPU
            if (! footerArea.isEmpty())
            {
                auto f = footerArea;
                g.setFont (theme::font (10.0f, true));
                const auto lat = p->getLatencySamples();
                g.setColour (lat > 0 ? theme::amber : theme::textDim);
                g.drawText ("LTNC " + juce::String (lat), f.removeFromLeft (f.getWidth() / 2), juce::Justification::centredLeft);

                if (sandbox::SandboxedPlugin::isSandboxed (p))
                {
                    g.setColour (theme::amber);
                    g.drawText ("ISO", f, juce::Justification::centredLeft);
                }

                g.setColour (theme::textDim);
                g.drawText (cpuText, f, juce::Justification::centredRight);
            }

            if (selected)
            {
                g.setColour (theme::amber);   // SuperRack: yellow frame around the plugin shown
                g.drawRoundedRectangle (b, 4.0f, 2.0f);
            }
        }
    };

    //==============================================================================
    /** INPUT: routing, latency, meter, trim, IN (rack on / bypassed). */
    struct InputSection : juce::Component
    {
        explicit InputSection (RackView& v) : view (v)
        {
            gain.get = [this] { auto* r = view.rack(); return r != nullptr ? r->inputGainDb.load() : 0.0f; };
            gain.set = [this] (float db) { if (auto* r = view.rack()) setLevelLinked (view.edit, *r, &Rack::inputGainDb, db, Rack::minInputGainDb, Rack::maxInputGainDb); };
            gain.onTouch = [this] { bindLevel (view, gain, "INPUT TRIM"); };
            gain.onEnd = [this] { view.session.markDirty(); };
            addAndMakeVisible (gain);

            addAndMakeVisible (onButton);
            styleButton (onButton, roleGreen);
            onButton.setClickingTogglesState (false);
            onButton.setTooltip ("Rack on (lit) / bypassed");
            onButton.onClick = [this] { if (auto* r = view.rack()) { toggleLinked (view.edit, *r, &Rack::bypassed); view.session.markDirty(); refresh(); } };
        }

        RackView& view;
        LevelControl gain { LevelControl::knob, -24.0f, 24.0f, 0.0f };
        juce::TextButton onButton { "IN" };
        juce::Rectangle<int> captionArea, routeArea, latencyArea, meterArea;
        juce::String shownRoute, shownLatency;
        int shownMeter[2] { -2, -2 };

        void refresh()
        {
            auto* r = view.rack();
            if (r == nullptr) return;

            onButton.setToggleState (! r->bypassed.load(), juce::dontSendNotification);
            onButton.setButtonText (r->bypassed.load() ? "BYPASS" : "IN");
            gain.colour = r->colour;
            if (! gain.dragging) gain.refresh();

            const auto route = inputText (view.session.getEngine(), *r);
            const auto latency = "Latency " + juce::String (r->totalLatencySamples.load());
            if (route != shownRoute || latency != shownLatency)
            {
                shownRoute = route; shownLatency = latency;
                repaint();
            }

            const auto& lv = view.levelsOf (r->getId());
            const int k[2] = { meterKey (lv.in[0]), meterKey (lv.in[1]) };
            if (k[0] != shownMeter[0] || k[1] != shownMeter[1]) { shownMeter[0] = k[0]; shownMeter[1] = k[1]; repaint (meterArea); }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (6, 6);
            captionArea = r.removeFromTop (18);
            routeArea = r.removeFromTop (30);
            r.removeFromTop (4);
            latencyArea = r.removeFromTop (18);
            r.removeFromTop (8);

            onButton.setBounds (r.removeFromBottom (44));
            r.removeFromBottom (6);
            gain.setBounds (r.removeFromBottom (juce::jmin (96, r.getWidth() + 16)));
            r.removeFromBottom (8);
            meterArea = r.withSizeKeepingCentre (juce::jmin (26, r.getWidth()), r.getHeight());
        }

        void paint (juce::Graphics& g) override
        {
            g.setColour (theme::panel);
            g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
            auto* r = view.rack();
            if (r == nullptr) return;

            drawCaption (g, captionArea, "INPUT");
            drawBox (g, routeArea, shownRoute);
            g.setColour (theme::textDim);
            g.setFont (theme::font (11.0f, true));
            g.drawText (shownLatency, latencyArea, juce::Justification::centred);
            drawMeterPair (g, meterArea.toFloat(), view.levelsOf (r->getId()).in, r->stereoInput.load());
        }
    };

    //==============================================================================
    /** OUTPUT: routing, meter, fader, MUTE / SOLO. */
    struct OutputSection : juce::Component
    {
        explicit OutputSection (RackView& v) : view (v)
        {
            fader.get = [this] { auto* r = view.rack(); return r != nullptr ? r->gainDb.load() : 0.0f; };
            fader.set = [this] (float db) { if (auto* r = view.rack()) setLevelLinked (view.edit, *r, &Rack::gainDb, db, -60.0f, 12.0f); };
            fader.onTouch = [this] { bindLevel (view, fader, "OUTPUT"); };
            fader.onEnd = [this] { view.session.markDirty(); };
            addAndMakeVisible (fader);

            for (auto* b : { &muteButton, &soloButton })
            {
                addAndMakeVisible (b);
                b->setClickingTogglesState (false);
            }
            styleButton (muteButton, roleRed);
            styleButton (soloButton, roleAmber);
            muteButton.onClick = [this] { if (auto* r = view.rack()) { toggleLinked (view.edit, *r, &Rack::muted); view.session.markDirty(); refresh(); } };
            soloButton.onClick = [this] { if (auto* r = view.rack()) { toggleLinked (view.edit, *r, &Rack::solo); view.session.markDirty(); refresh(); } };
        }

        RackView& view;
        LevelControl fader { LevelControl::fader, -60.0f, 12.0f, -12.0f };
        juce::TextButton muteButton { "MUTE" }, soloButton { "SOLO" };
        juce::Rectangle<int> captionArea, routeArea, meterArea;
        juce::String shownRoute;
        int shownMeter[2] { -2, -2 };

        void refresh()
        {
            auto* r = view.rack();
            if (r == nullptr) return;

            muteButton.setToggleState (r->muted.load(), juce::dontSendNotification);
            soloButton.setToggleState (r->solo.load(), juce::dontSendNotification);
            fader.colour = r->colour;
            if (! fader.dragging) fader.refresh();

            const auto route = outputText (view.session.getEngine(), *r);
            if (route != shownRoute) { shownRoute = route; repaint(); }

            const auto& lv = view.levelsOf (r->getId());
            const int k[2] = { meterKey (lv.out[0]), meterKey (lv.out[1]) };
            if (k[0] != shownMeter[0] || k[1] != shownMeter[1]) { shownMeter[0] = k[0]; shownMeter[1] = k[1]; repaint (meterArea); }
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (6, 6);
            captionArea = r.removeFromTop (18);
            routeArea = r.removeFromTop (30);
            r.removeFromTop (8);

            auto buttons = r.removeFromBottom (44);
            muteButton.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2).withTrimmedRight (2));
            soloButton.setBounds (buttons.withTrimmedLeft (2));
            r.removeFromBottom (6);

            meterArea = r.removeFromLeft (16).withTrimmedTop (12).withTrimmedBottom (30);
            r.removeFromLeft (4);
            fader.setBounds (r);
        }

        void paint (juce::Graphics& g) override
        {
            g.setColour (theme::panel);
            g.fillRoundedRectangle (getLocalBounds().toFloat(), 6.0f);
            auto* r = view.rack();
            if (r == nullptr) return;

            drawCaption (g, captionArea, "OUTPUT");
            drawBox (g, routeArea, shownRoute);
            drawMeterPair (g, meterArea.toFloat(), view.levelsOf (r->getId()).out, true);
        }
    };

    //==============================================================================
    /** Rack name in the header: colour band, tap = list of racks. */
    struct RackTitle : TouchArea
    {
        juce::String name;
        juce::Colour colour = theme::accent;

        void set (const juce::String& n, juce::Colour c)
        {
            if (n != name || c != colour) { name = n; colour = c; repaint(); }
        }

        void paint (juce::Graphics& g) override
        {
            auto b = getLocalBounds().toFloat().reduced (1.0f);
            g.setColour (theme::panel);
            g.fillRoundedRectangle (b, 5.0f);
            g.setColour (colour);
            g.fillRoundedRectangle (b.removeFromLeft (8.0f), 3.0f);

            auto t = getLocalBounds().reduced (14, 2);
            drawChevron (g, t.removeFromRight (18).toFloat(), theme::textDim);
            g.setColour (theme::text);
            g.setFont (theme::font (22.0f, true));
            g.drawFittedText (name, t, juce::Justification::centred, 1, 0.6f);
        }
    };
}

//==============================================================================

struct RackView::Parts
{
    explicit Parts (RackView& v) : view (v), input (v), output (v)
    {
        for (int n = 0; n < Rack::maxSlots; ++n)
            cards.add (new PluginCard (v, n));
    }

    RackView& view;
    juce::TextButton prevButton { juce::String::fromUTF8 ("\xe2\x97\x80") }, nextButton { juce::String::fromUTF8 ("\xe2\x96\xb6") };
    juce::TextButton bypassButton { "BYPASS" }, windowButton { "WINDOW" }, lockButton { "LOCK" }, overviewButton { "OVERVIEW" };
    RackTitle title;
    InputSection input;
    juce::OwnedArray<PluginCard> cards;
    EditorHost host;
    OutputSection output;
    SlidePanel slide;
    juce::Rectangle<int> pluginNameArea, cardsArea;
    juce::String shownPlugin;
    int captureTick = 0;                        // picture of the embedded editor for its card
    const juce::String dot = juce::String::fromUTF8 ("  \xc2\xb7  ");
};

//==============================================================================
RackView::RackView (Session& s, EditController& e, juce::PropertiesFile& p)
    : session (s), edit (e), settings (p), parts (std::make_unique<Parts> (*this))
{
    locked = settings.getBoolValue ("liveLock", false);
    auto& P = *parts;

    for (auto* b : { &P.prevButton, &P.nextButton, &P.bypassButton, &P.windowButton, &P.lockButton, &P.overviewButton })
    {
        addAndMakeVisible (b);
        styleButton (*b, roleAccent);
        b->setClickingTogglesState (false);
    }
    styleButton (P.bypassButton, roleAmber);
    styleButton (P.lockButton, roleRed);

    P.overviewButton.onClick = [this] { if (onOverview) onOverview(); };
    P.overviewButton.setTooltip ("Back to all the racks");
    P.host.onOverflow = [this] (juce::Point<int> o) { editorOverflow (o); };
    P.prevButton.onClick = [this] { step (-1); };
    P.nextButton.onClick = [this] { step (1); };
    P.prevButton.setTooltip ("Previous rack");
    P.nextButton.setTooltip ("Next rack");
    P.bypassButton.setTooltip ("Bypass the plugin shown");
    P.windowButton.setTooltip ("Open the plugin shown in its own window");
    P.lockButton.setTooltip ("Live lock: plugins can't be inserted, removed or replaced from here");

    P.bypassButton.onClick = [this]
    {
        if (auto* r = rack(); r != nullptr && r->getPlugin (selectedSlot) != nullptr)
        {
            toggleSlotLinked (edit, *r, selectedSlot);
            session.markDirty();
        }
    };

    P.windowButton.onClick = [this]
    {
        if (auto* r = rack())
            if (auto* pl = r->getPlugin (selectedSlot))
                PluginWindow::show (*pl, r->name + parts->dot + pl->getName());   // takes the editor back
    };

    P.lockButton.onClick = [this]
    {
        locked = ! locked;
        settings.setValue ("liveLock", locked);
        update();
    };

    P.title.onTap = [this] { showRackList (parts->title); };
    P.title.onLongPress = P.title.onTap;
    addAndMakeVisible (P.title);

    P.host.actionButton.onClick = [this]
    {
        auto* r = rack();
        if (r == nullptr) return;
        auto* pl = r->getPlugin (selectedSlot);

        if (pl == nullptr)
            openInsertBrowser (*r, juce::jmax (0, firstFreeSlot (*r)), parts->host.actionButton);
        else if (PluginWindow::isOpenFor (pl))
        {
            PluginWindow::closeWindowFor (pl);   // bring it back here
            parts->host.show (pl);
        }
        else
            PluginWindow::show (*pl, r->name + parts->dot + pl->getName());   // isolated plugin: its own window
    };

    addAndMakeVisible (P.input);
    for (auto* c : P.cards)
        addAndMakeVisible (c);
    addAndMakeVisible (P.host);
    addAndMakeVisible (P.output);
    addAndMakeVisible (P.slide);

    // a floating window wants the editor we embed, or the plugin goes: give it back first
    PluginWindow::onEditorNeeded = [safe = juce::Component::SafePointer<RackView> (this)] (const juce::AudioPluginInstance* pl)
    {
        if (safe != nullptr && (pl == nullptr || pl == safe->parts->host.plugin))
            safe->parts->host.release();
    };
}

RackView::~RackView()
{
    PluginWindow::onEditorNeeded = nullptr;
    meterRack (-1);
    parts->host.onOverflow = nullptr;
    parts->host.release();
}

void RackView::meterRack (int id)
{
    if (id != meteredRack)
    {
        if (auto* old = session.getEngine().findRack (meteredRack))
            old->slotMetersOn = false;
        meteredRack = id;
    }
    // set every time: after a session load another rack object can have the same id
    if (auto* r = session.getEngine().findRack (id))
        r->slotMetersOn = true;
}

/** A plugin editor that doesn't fit: the window grows (window mode, within the screen); what is
    still missing, the editor covers (it goes over the sections around it). */
void RackView::editorOverflow (juce::Point<int> o)
{
    if ((o.x > 0 || o.y > 0) && onNeedsSpace)
        onNeedsSpace (o.x, o.y);
}

Rack* RackView::rack() const
{
    return session.getEngine().findRack (selectedRack);
}

void RackView::releaseEditor()
{
    parts->host.show (nullptr);
    meterRack (-1);
}

void RackView::showRack (int id, int slot)
{
    if (id != selectedRack)
    {
        selectedRack = id;
        selectedSlot = -1;
        parts->slide.target = {};   // was bound to a control of the other rack
        edit.clickRack (id, {});
    }

    if (slot >= 0)
        selectedSlot = slot;

    update();
}

void RackView::step (int delta)
{
    auto& engine = session.getEngine();
    if (engine.getNumRacks() == 0) return;

    auto* r = rack();
    int i = r != nullptr ? engine.indexOf (*r) : 0;
    i = (i + delta + engine.getNumRacks()) % engine.getNumRacks();
    showRack (engine.getRack (i).getId());
}

const RackView::Levels& RackView::levelsOf (int id)
{
    static const Levels none;
    return id == levelsRack ? levels : none;
}

void RackView::update()
{
    auto& engine = session.getEngine();
    auto& P = *parts;
    auto* r = rack();

    if (r == nullptr && engine.getNumRacks() > 0)
    {
        showRack (engine.getRack (0).getId());
        return;
    }

    if (r == nullptr)
    {
        P.host.show (nullptr);
        P.host.message = "No racks";
        P.host.actionButton.setVisible (false);
        P.host.repaint();
        return;
    }

    meterRack (r->getId());

    // meters (own reader: the rack strip in the main window reads the other one)
    if (levelsRack != r->getId()) { levels = {}; levelsRack = r->getId(); }
    auto finite = [] (float v) { return std::isfinite (v) ? juce::jmin (v, 4.0f) : 4.0f; };
    for (int c = 0; c < 2; ++c)
    {
        levels.in[c]  = juce::jmax (finite (r->inMeter[c].readAndResetAlt()),  finite (levels.in[c] * 0.82f));
        levels.out[c] = juce::jmax (finite (r->outMeter[c].readAndResetAlt()), finite (levels.out[c] * 0.82f));
    }

    // a slot that lost its plugin: the first plugin of the rack, else stay (to insert there)
    if (selectedSlot < 0 || r->getPlugin (selectedSlot) == nullptr)
        for (int n = 0; n < Rack::maxSlots; ++n)
            if (r->getPlugin (n) != nullptr) { selectedSlot = n; break; }

    auto* p = selectedSlot >= 0 ? r->getPlugin (selectedSlot) : nullptr;
    auto* old = P.host.plugin;
    P.host.setHiddenForModal (juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0);

    if (p != P.host.plugin || (p != nullptr && P.host.embedded == PluginWindow::isOpenFor (p)))
    {
        P.host.show (p);
    }

    // the card of the plugin shown keeps a picture of its editor (0.5 s after it appears, then every 3 s)
    if (old != P.host.plugin)
        P.captureTick = 0;
    if (P.host.editor != nullptr && P.host.editor->isShowing() && P.host.plugin != nullptr
        && (++P.captureTick == 15 || P.captureTick % 90 == 0))
        PluginThumbnails::get().captureFrom (P.host.plugin, *P.host.editor);

    if (old != P.host.plugin && P.slide.target.owner == old && old != nullptr)
        P.slide.target = {};   // bound to a knob of the plugin that left

    // what the editor area says when it holds no editor
    const bool floating = p != nullptr && PluginWindow::isOpenFor (p);
    const bool isolated = p != nullptr && sandbox::SandboxedPlugin::isSandboxed (p);
    P.host.message = p == nullptr ? (locked ? "Empty rack (locked)" : "Empty rack")
                   : floating ? p->getName() + " is open in its own window"
                   : isolated ? p->getName() + " runs isolated: its editor opens in its own window" : juce::String();
    P.host.actionButton.setButtonText (p == nullptr ? "+  ADD PLUGIN" : floating ? "SHOW IT HERE" : "OPEN PLUGIN WINDOW");
    P.host.actionButton.setVisible (P.host.editor == nullptr && (p != nullptr || ! locked));
    P.host.repaint();

    P.bypassButton.setEnabled (p != nullptr);
    P.windowButton.setEnabled (p != nullptr && ! floating);
    P.bypassButton.setToggleState (p != nullptr && r->getSlot (selectedSlot).bypassed.load(), juce::dontSendNotification);
    P.lockButton.setToggleState (locked, juce::dontSendNotification);

    // a knob grabbed in the plugin editor -> Touch & Slide
    if (const int idx = P.host.gestureParam.exchange (-1); idx >= 0 && P.host.plugin != nullptr)
    {
        auto& params = P.host.plugin->getParameters();

        if (idx < params.size())
        {
            auto* param = params[idx];
            auto* plug = P.host.plugin;
            auto* hostPtr = &P.host;
            auto alive = [hostPtr, plug] { return hostPtr->plugin == plug; };

            bindSlide ([param, alive] { return alive() ? param->getValue() : 0.0f; },
                       [param, alive] (float v) { if (alive()) param->setValueNotifyingHost (v); },
                       [param, plug, alive] { return alive() ? plug->getName() + "\n" + param->getName (40) : juce::String(); },
                       [param, alive]
                       {
                           if (! alive()) return juce::String();
                           const auto label = param->getLabel().trim();
                           return param->getCurrentValueAsText() + (label.isEmpty() ? juce::String() : " " + label);
                       },
                       [param, alive] (bool starting) { if (! alive()) return; if (starting) param->beginChangeGesture(); else param->endChangeGesture(); },
                       plug);
        }
    }

    P.title.set (r->name, r->colour);
    const auto pluginName = p != nullptr ? p->getName() + (r->getSlot (selectedSlot).bypassed.load() ? "  (bypassed)" : "") : juce::String();
    if (pluginName != P.shownPlugin)
    {
        P.shownPlugin = pluginName;
        repaint (P.pluginNameArea);
    }

    if (onTitleChanged)
        onTitleChanged (r->name);

    P.input.refresh();
    P.output.refresh();
    for (auto* c : P.cards)
        c->refresh();
    P.slide.update();
}

void RackView::bindSlide (std::function<float()> get, std::function<void (float)> set,
                          std::function<juce::String()> name, std::function<juce::String()> text,
                          std::function<void (bool)> gesture, const void* owner)
{
    auto& t = parts->slide.target;
    t.get = std::move (get);
    t.set = std::move (set);
    t.name = std::move (name);
    t.text = std::move (text);
    t.gesture = std::move (gesture);
    t.owner = owner;
    parts->slide.update();
    parts->slide.repaint();
}

void RackView::openInsertBrowser (Rack& r, int slot, juce::Component& anchor)
{
    if (locked)
        return;

    auto browser = std::make_unique<PluginBrowser> (session.getPluginManager(),
        [safe = juce::Component::SafePointer<RackView> (this), id = r.getId(), slot] (const juce::PluginDescription& d)
        {
            if (safe == nullptr || locked) return;
            auto* target = safe->session.getEngine().findRack (id);
            if (target == nullptr) return;

            auto report = [d] (const juce::String& error)
            {
                if (error.isNotEmpty())
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Could not load " + d.name, error);
            };

            // into an empty slot: the racks of the edit group get it too (a full rack is skipped)
            juce::Array<Rack*> others;
            if (target->getPlugin (slot) == nullptr && ! target->getSlot (slot).heldPlugin.isValid())
                others = safe->edit.linkedRacks (*target, {}, EditController::Link::plugin);

            auto oneStep = std::make_shared<bool> (false);
            safe->session.loadPlugin (*target, slot, d, report, oneStep);

            for (auto* r : others)
            {
                const bool sameFree = r->getPlugin (slot) == nullptr && ! r->getSlot (slot).heldPlugin.isValid();

                if (const auto n = sameFree ? slot : firstFreeSlot (*r); n >= 0)
                    safe->session.loadPlugin (*r, n, d, report, oneStep);
            }
            safe->selectedSlot = slot;
        });

    auto* top = getTopLevelComponent();
    juce::CallOutBox::launchAsynchronously (std::move (browser), top->getLocalArea (&anchor, anchor.getLocalBounds()), top);
}

void RackView::showSlotMenu (Rack& r, int slot, juce::Component& anchor)
{
    auto* p = r.getPlugin (slot);
    juce::PopupMenu m;
    const auto dot = parts->dot;
    const auto a = juce::Component::SafePointer<juce::Component> (&anchor);
    const auto id = r.getId();
    auto safe = juce::Component::SafePointer<RackView> (this);
    auto withRack = [safe, id] (std::function<void (RackView&, Rack&)> fn)
    {
        return [safe, id, fn]
        {
            if (safe == nullptr) return;
            if (auto* target = safe->session.getEngine().findRack (id))
                fn (*safe, *target);
        };
    };

    if (p != nullptr)
    {
        m.addSectionHeader (p->getName());
        m.addItem ("Show here", withRack ([slot] (RackView& v, Rack& t) { v.showRack (t.getId(), slot); }));
        m.addItem ("Open in its own window", withRack ([slot, dot] (RackView&, Rack& t)
        {
            if (auto* q = t.getPlugin (slot))
                PluginWindow::show (*q, t.name + dot + q->getName());
        }));
        m.addItem ("Bypass", true, r.getSlot (slot).bypassed.load(), withRack ([slot] (RackView& v, Rack& t)
        {
            toggleSlotLinked (v.edit, t, slot);
            v.session.markDirty();
        }));
        m.addSeparator();
        m.addItem ("Replace...", ! locked, false, withRack ([slot, a] (RackView& v, Rack& t) { v.openInsertBrowser (t, slot, a != nullptr ? *a : (juce::Component&) v); }));
        m.addItem ("Remove", ! locked, false, withRack ([slot] (RackView& v, Rack& t)
        {
            auto where = v.edit.linkedSlots (t, slot, {}, EditController::Link::plugin);
            where.insert (where.begin(), { &t, slot });
            v.session.removePlugins (where);
        }));
    }
    else if (r.getSlot (slot).heldPlugin.isValid())
    {
        m.addSectionHeader (Session::heldPluginName (r, slot) + ": crashed StageRack while loading");
        m.addItem ("Try loading again", ! locked, false, withRack ([slot] (RackView& v, Rack& t) { v.session.retryHeldPlugin (t, slot); }));
        m.addItem ("Replace...", ! locked, false, withRack ([slot, a] (RackView& v, Rack& t) { v.openInsertBrowser (t, slot, a != nullptr ? *a : (juce::Component&) v); }));
        m.addItem ("Remove", ! locked, false, withRack ([slot] (RackView& v, Rack& t) { v.session.removePlugins ({ { &t, slot } }); }));
    }
    else
    {
        m.addItem ("Add plugin...", ! locked, false, withRack ([slot, a] (RackView& v, Rack& t) { v.openInsertBrowser (t, slot, a != nullptr ? *a : (juce::Component&) v); }));
    }

    if (locked)
        m.addItem ("Locked: unlock with LOCK", false, false, [] {});

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&anchor).withStandardItemHeight (34));
}

void RackView::showRackList (juce::Component& anchor)
{
    auto& engine = session.getEngine();
    juce::PopupMenu m;
    auto safe = juce::Component::SafePointer<RackView> (this);

    for (int i = 0; i < engine.getNumRacks(); ++i)
    {
        auto& r = engine.getRack (i);
        const auto id = r.getId();
        m.addItem (juce::String (i + 1) + "   " + r.name, true, id == selectedRack,
                   [safe, id] { if (safe != nullptr) safe->showRack (id); });
    }

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&anchor).withStandardItemHeight (34)
                         .withMinimumWidth (anchor.getWidth()));
}

void RackView::resized()
{
    auto& P = *parts;
    auto r = getLocalBounds().reduced (6);

    auto header = r.removeFromTop (50).reduced (0, 3);
    const int titleW = juce::jlimit (200, 380, getWidth() / 4);
    P.overviewButton.setBounds (header.removeFromLeft (110));
    header.removeFromLeft (10);
    P.prevButton.setBounds (header.removeFromLeft (56));
    header.removeFromLeft (4);
    P.title.setBounds (header.removeFromLeft (titleW));
    header.removeFromLeft (4);
    P.nextButton.setBounds (header.removeFromLeft (56));
    header.removeFromLeft (10);
    P.lockButton.setBounds (header.removeFromRight (90));
    header.removeFromRight (12);
    P.windowButton.setBounds (header.removeFromRight (100));
    header.removeFromRight (4);
    P.bypassButton.setBounds (header.removeFromRight (100));
    header.removeFromRight (8);
    P.pluginNameArea = header;
    r.removeFromTop (6);

    // INPUT | PLUGINS | editor | OUTPUT | Touch & Slide
    P.input.setBounds (r.removeFromLeft (juce::jlimit (96, 120, getWidth() / 12)));
    r.removeFromLeft (6);

    P.cardsArea = r.removeFromLeft (juce::jlimit (170, 240, getWidth() / 6));
    {
        const int gap = 3;
        const int h = (P.cardsArea.getHeight() - gap * (Rack::maxSlots - 1)) / Rack::maxSlots;
        auto c = P.cardsArea;
        for (auto* card : P.cards)
        {
            card->setBounds (c.removeFromTop (h));
            c.removeFromTop (gap);
        }
    }
    r.removeFromLeft (6);

    P.slide.setBounds (r.removeFromRight (getWidth() >= 1100 ? 120 : 96));
    r.removeFromRight (6);
    P.output.setBounds (r.removeFromRight (juce::jlimit (96, 120, getWidth() / 12)));
    r.removeFromRight (6);
    P.host.spill = getLocalBounds().withTrimmedTop (P.input.getY()).reduced (2) - r.getPosition();
    P.host.setBounds (r);
    P.host.layoutEditor();
}

void RackView::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg);
    g.setColour (theme::text);
    g.setFont (theme::font (17.0f, true));
    g.drawFittedText (parts->shownPlugin, parts->pluginNameArea, juce::Justification::centredLeft, 1, 0.7f);
}

void RackView::lookAndFeelChanged()
{
    restyleAll (*this);
    repaint();
}

//==============================================================================
/** One rack in the Overview ("half rack"): name, the 8 plugins (square = on/off), IN / OUT meters,
    a touch fader, MUTE / SOLO. */
struct LiveOverview::Strip final : public juce::Component
{
    Strip (LiveOverview& o, int id) : owner (o), rackId (id)
    {
        for (auto* b : { &muteButton, &soloButton })
        {
            addAndMakeVisible (b);
            b->setClickingTogglesState (false);
        }
        styleButton (muteButton, roleRed);
        styleButton (soloButton, roleAmber);
        if (auto* r = rack())   // forget the peaks held since the last time somebody read them
            for (int c = 0; c < 2; ++c) { r->inMeter[c].readAndResetAlt(); r->outMeter[c].readAndResetAlt(); }
        muteButton.onClick = [this] { if (auto* r = rack()) { toggleLinked (owner.edit, *r, &Rack::muted); owner.session.markDirty(); update(); } };
        soloButton.onClick = [this] { if (auto* r = rack()) { toggleLinked (owner.edit, *r, &Rack::solo); owner.session.markDirty(); update(); } };

        fader.get = [this] { auto* r = rack(); return r != nullptr ? r->gainDb.load() : 0.0f; };
        fader.set = [this] (float db) { if (auto* r = rack()) setLevelLinked (owner.edit, *r, &Rack::gainDb, db, -60.0f, 12.0f); };
        fader.onEnd = [this] { owner.session.markDirty(); };
        addAndMakeVisible (fader);
    }

    LiveOverview& owner;
    const int rackId;
    juce::TextButton muteButton { "M" }, soloButton { "S" };
    LevelControl fader { LevelControl::fader, -60.0f, 12.0f, -12.0f };
    juce::Rectangle<int> inMeterArea, outMeterArea;
    float in[2] {}, out[2] {};
    juce::String key;
    int shownMeters[4] { -2, -2, -2, -2 };

    Rack* rack() const { return owner.session.getEngine().findRack (rackId); }

    juce::Rectangle<int> headerArea() const   { return getLocalBounds().removeFromTop (46); }
    juce::Rectangle<int> pluginArea() const
    {
        // the top part: 8 rows of at most 40 px, never more than ~45 % of the strip
        auto a = getLocalBounds().withTrimmedTop (50).reduced (5, 0);
        const int rowH = juce::jlimit (16, 40, (int) (getHeight() * 0.45f) / Rack::maxSlots);
        return a.withHeight (rowH * Rack::maxSlots);
    }
    juce::Rectangle<int> rowArea (int slot) const
    {
        auto a = pluginArea();
        const int h = a.getHeight() / Rack::maxSlots;
        return { a.getX(), a.getY() + slot * h, a.getWidth(), h - 3 };
    }
    int ledWidth (juce::Rectangle<int> row) const   { return juce::jmin (30, row.getHeight() + 4, row.getWidth() / 3); }

    void update()
    {
        auto* r = rack();
        if (r == nullptr) return;

        auto finite = [] (float v) { return std::isfinite (v) ? juce::jmin (v, 4.0f) : 4.0f; };
        for (int c = 0; c < 2; ++c)
        {
            in[c]  = juce::jmax (finite (r->inMeter[c].readAndResetAlt()),  finite (in[c] * 0.82f));
            out[c] = juce::jmax (finite (r->outMeter[c].readAndResetAlt()), finite (out[c] * 0.82f));
        }

        juce::String k;
        k << r->name << r->colour.toString() << (int) r->muted.load() << (int) r->solo.load() << (int) r->bypassed.load()
          << (int) r->stereoInput.load() << '|' << owner.session.getEngine().indexOf (*r);
        for (int n = 0; n < Rack::maxSlots; ++n)
            if (auto* p = r->getPlugin (n))
                k << '|' << p->getName() << (int) r->getSlot (n).bypassed.load();
            else
                k << "|-" << Session::heldPluginName (*r, n);

        muteButton.setToggleState (r->muted.load(), juce::dontSendNotification);
        soloButton.setToggleState (r->solo.load(), juce::dontSendNotification);
        fader.colour = r->muted.load() ? theme::textDim : r->colour;
        if (! fader.dragging) fader.refresh();

        if (k != key) { key = k; repaint(); return; }

        const int m[4] = { meterKey (in[0]), meterKey (in[1]), meterKey (out[0]), meterKey (out[1]) };
        if (m[0] != shownMeters[0] || m[1] != shownMeters[1]) repaint (inMeterArea);
        if (m[2] != shownMeters[2] || m[3] != shownMeters[3]) repaint (outMeterArea);
        std::copy (m, m + 4, shownMeters);
    }

    void resized() override
    {
        auto b = getLocalBounds().withTrimmedTop (pluginArea().getBottom() + 6).reduced (5, 0).withTrimmedBottom (5);
        auto buttons = b.removeFromBottom (44);
        muteButton.setBounds (buttons.removeFromLeft (buttons.getWidth() / 2).withTrimmedRight (2));
        soloButton.setBounds (buttons.withTrimmedLeft (2));
        b.removeFromBottom (6);

        // IN meter (thin) | fader | OUT meter
        auto meters = b.withTrimmedTop (12).withTrimmedBottom (30);
        inMeterArea = meters.removeFromLeft (8);
        outMeterArea = meters.removeFromRight (14);
        b.removeFromLeft (10);
        b.removeFromRight (16);
        fader.setBounds (b);
    }

    void paint (juce::Graphics& g) override
    {
        auto* r = rack();
        if (r == nullptr) return;

        auto bounds = getLocalBounds().toFloat();
        g.setColour (theme::tinted (theme::panel, r->colour, 0.18f));
        g.fillRoundedRectangle (bounds, 6.0f);
        g.setColour (r->colour);
        g.fillRoundedRectangle (bounds.removeFromTop (5.0f), 2.0f);

        // number + name (tap = Rack view)
        auto h = headerArea().reduced (6, 4).withTrimmedTop (4);
        g.setColour (theme::textDim);
        g.setFont (theme::font (11.0f, true));
        g.drawText (juce::String (owner.session.getEngine().indexOf (*r) + 1).paddedLeft ('0', 2), h.removeFromTop (12), juce::Justification::centredLeft);
        g.setColour (r->bypassed.load() ? theme::textDim : theme::text);
        g.setFont (theme::font (getWidth() < 110 ? 14.0f : 16.0f, true));
        g.drawFittedText (r->name, h, juce::Justification::centredLeft, 1, 0.6f);

        // plugins
        for (int n = 0; n < Rack::maxSlots; ++n)
        {
            auto row = rowArea (n);
            auto* p = r->getPlugin (n);
            g.setColour (p != nullptr ? theme::slot : theme::slot.withAlpha (0.35f));
            g.fillRoundedRectangle (row.toFloat(), 4.0f);
            if (p == nullptr)
            {
                if (r->getSlot (n).heldPlugin.isValid())   // left out: it crashed StageRack while loading
                {
                    g.setColour (theme::amber);
                    g.setFont (theme::font (10.0f, true));
                    g.drawFittedText (Session::heldPluginName (*r, n) + " (not loaded)", row.reduced (5, 0), juce::Justification::centredLeft, 1, 0.7f);
                }
                continue;
            }

            const bool on = ! r->getSlot (n).bypassed.load();
            auto led = row.removeFromLeft (ledWidth (row)).reduced (4).toFloat();
            g.setColour (on ? theme::accent : theme::textDim.withAlpha (0.3f));
            g.fillRoundedRectangle (led, 3.0f);
            g.setColour (on ? theme::text : theme::textDim);
            g.setFont (theme::font (juce::jlimit (10.0f, 14.0f, row.getHeight() * 0.4f), true));
            g.drawFittedText (p->getName(), row.reduced (3, 0), juce::Justification::centredLeft, row.getHeight() >= 30 ? 2 : 1, 0.7f);
        }

        drawMeterPair (g, inMeterArea.toFloat(), in, r->stereoInput.load());
        drawMeterPair (g, outMeterArea.toFloat(), out, true);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        const auto d = e.getOffsetFromDragStart();
        if (std::abs (d.x) > 80 && std::abs (d.x) > 2 * std::abs (d.y))   // swipe = other layer
        {
            owner.stepLayer (d.x < 0 ? 1 : -1);
            return;
        }
        if (e.getDistanceFromDragStart() > 8 || owner.onOpenRack == nullptr) return;
        auto* r = rack();
        if (r == nullptr) return;
        const auto pos = e.getPosition();

        if (headerArea().contains (pos)) { owner.onOpenRack (rackId, -1); return; }

        for (int n = 0; n < Rack::maxSlots; ++n)
        {
            auto row = rowArea (n);
            if (! row.contains (pos)) continue;

            if (r->getPlugin (n) != nullptr && row.removeFromLeft (ledWidth (row)).contains (pos))
            {
                toggleSlotLinked (owner.edit, *r, n);
                owner.session.markDirty();
                update();
            }
            else
                owner.onOpenRack (rackId, n);
            return;
        }
    }
};

LiveOverview::LiveOverview (Session& s, EditController& e) : session (s), edit (e)
{
    addAndMakeVisible (rackViewButton);
    styleButton (rackViewButton, roleAccent);
    rackViewButton.onClick = [this] { if (onRackView) onRackView(); };
    rackViewButton.setTooltip ("Back to the Rack view");
    for (auto* b : { &prevLayer, &nextLayer })
    {
        addAndMakeVisible (b);
        styleButton (*b, roleAccent);
    }
    prevLayer.onClick = [this] { stepLayer (-1); };
    nextLayer.onClick = [this] { stepLayer (1); };
}

LiveOverview::~LiveOverview() = default;

int LiveOverview::numLayers() const
{
    return juce::jmax (1, (shownIds.size() + perLayer() - 1) / perLayer());
}

void LiveOverview::setLayer (int l)
{
    l = juce::jlimit (0, numLayers() - 1, l);
    if (l == layer && laidOutLayer == l) return;
    layer = l;
    resized();
    repaint();
}

void LiveOverview::stepLayer (int delta)   { setLayer (layer + delta); }

void LiveOverview::showLayerOf (int rackId)
{
    syncStrips();
    const auto i = shownIds.indexOf (rackId);
    if (i >= 0) setLayer (i / perLayer());
}

void LiveOverview::syncStrips()
{
    auto& engine = session.getEngine();
    juce::Array<int> ids;
    for (int i = 0; i < engine.getNumRacks(); ++i)
        if (! session.isHiddenInFolder (engine.getRack (i)))
            ids.add (engine.getRack (i).getId());

    if (ids == shownIds && laidOutPerLayer == perLayer()) return;
    shownIds = ids;
    strips.clear();
    for (auto id : ids)
        addChildComponent (strips.add (new Strip (*this, id)));

    // one button per layer ("1-8", "9-16", ...)
    layerButtons.clear();
    for (int l = 0; l < numLayers(); ++l)
    {
        const int first = l * perLayer() + 1, last = juce::jmin (ids.size(), (l + 1) * perLayer());
        auto* b = layerButtons.add (new juce::TextButton (first == last ? juce::String (first) : juce::String (first) + "-" + juce::String (last)));
        styleButton (*b, roleAccent);
        b->setClickingTogglesState (false);
        b->onClick = [this, l] { setLayer (l); };
        addAndMakeVisible (b);
    }
    layer = juce::jlimit (0, numLayers() - 1, layer);
    laidOutLayer = -1;
    resized();
    repaint();
}

void LiveOverview::resetMeters()
{
    for (auto* st : strips)
        if (auto* r = st->rack())
            for (int c = 0; c < 2; ++c) { r->inMeter[c].readAndResetAlt(); r->outMeter[c].readAndResetAlt(); st->in[c] = st->out[c] = 0.0f; }
}

void LiveOverview::update()
{
    syncStrips();
    for (auto* st : strips)
        if (st->isVisible())
            st->update();
}

void LiveOverview::resized()
{
    auto r = getLocalBounds().reduced (6);
    auto header = r.removeFromTop (50).reduced (0, 3);
    rackViewButton.setBounds (header.removeFromLeft (130));
    header.removeFromLeft (8);
    titleArea = header.removeFromLeft (150);

    // layers: ◀ [1-8] [9-16] ... ▶  (the buttons only if they fit)
    nextLayer.setBounds (header.removeFromRight (56));
    header.removeFromRight (4);
    const int n = layerButtons.size();
    const int bw = n > 0 ? juce::jmin (110, (header.getWidth() - 60) / n) : 0;
    const bool buttonsFit = bw >= 58;
    if (buttonsFit)
    {
        auto row = header.removeFromRight (bw * n);
        for (int l = n; --l >= 0;)
            layerButtons[l]->setBounds (row.removeFromRight (bw).withTrimmedLeft (3));
    }
    for (int l = 0; l < n; ++l)
    {
        layerButtons[l]->setVisible (buttonsFit);
        layerButtons[l]->setToggleState (l == layer, juce::dontSendNotification);
    }
    header.removeFromRight (4);
    prevLayer.setBounds (header.removeFromRight (56));
    layerTextArea = buttonsFit ? juce::Rectangle<int>() : header;
    prevLayer.setEnabled (layer > 0);
    nextLayer.setEnabled (layer < numLayers() - 1);
    r.removeFromTop (6);

    // the strips of this layer, always perLayer() wide (a short last layer leaves room on the right)
    const int per = perLayer(), gap = 5;
    const int w = (r.getWidth() - gap * (per - 1)) / per;
    for (int i = 0; i < strips.size(); ++i)
    {
        const int pos = i - layer * per;
        const bool shown = pos >= 0 && pos < per;
        strips[i]->setVisible (shown);
        if (shown) strips[i]->setBounds (r.getX() + pos * (w + gap), r.getY(), w, r.getHeight());
    }
    laidOutLayer = layer;
    laidOutPerLayer = per;
}

void LiveOverview::paint (juce::Graphics& g)
{
    g.fillAll (theme::bg);
    g.setColour (theme::text);
    g.setFont (theme::font (17.0f, true));
    g.drawText ("OVERVIEW", titleArea, juce::Justification::centredLeft);
    if (! layerTextArea.isEmpty())
    {
        g.setFont (theme::font (15.0f, true));
        g.drawText ("LAYER " + juce::String (layer + 1) + " / " + juce::String (numLayers()), layerTextArea, juce::Justification::centredRight);
    }
}

void LiveOverview::lookAndFeelChanged()
{
    restyleAll (*this);
    repaint();
}

//==============================================================================
struct RackWindow::Content final : public juce::Component
{
    void resized() override
    {
        for (auto* c : getChildren())
            c->setBounds (getLocalBounds());
    }
};

static juce::Rectangle<int> secondDisplayArea()
{
    auto& displays = juce::Desktop::getInstance().getDisplays();
    for (auto& d : displays.displays)
        if (! d.isMain)
            return d.userArea;
    return {};
}

RackWindow::RackWindow (RackView& v, juce::PropertiesFile& p)
    : juce::DocumentWindow ("Second Screen", theme::bg, juce::DocumentWindow::allButtons),
      view (v), overview (v.session, v.edit), settings (p), content (std::make_unique<Content>())
{
    setUsingNativeTitleBar (true);
    setResizable (true, false);
    setResizeLimits (900, 560, 10000, 10000);

    content->addChildComponent (overview);
    overview.onOpenRack = [this] (int rackId, int slot)
    {
        view.showRack (rackId, slot);
        showOverview (false);
    };
    overview.onRackView = [this] { showOverview (false); };
    setContentNonOwned (content.get(), false);

    const auto state = settings.getValue ("rackWindowBounds");
    if (state.isEmpty() || ! restoreWindowStateFromString (state))
    {
        // first time: the second display if there is one (a touch screen for the show)
        if (auto area = secondDisplayArea(); ! area.isEmpty())
            setBounds (area);
        else
            centreWithSize (1400, 860);
    }
}

RackWindow::~RackWindow()
{
    saveBounds();
    detachView();
    clearContentComponent();
}

void RackWindow::saveBounds()
{
    settings.setValue ("rackWindowBounds", getWindowStateAsString());
}

void RackWindow::updateTitle()
{
    const auto dot = juce::String::fromUTF8 ("  \xc2\xb7  ");
    const auto t = "Second Screen" + dot + (overviewShown ? juce::String ("Overview") : lastRackName);
    if (getName() != t) setName (t);
}

void RackWindow::present()
{
    if (view.getParentComponent() != content.get())
    {
        content->addChildComponent (view);
        content->resized();
        view.onTitleChanged = [this] (const juce::String& rackName)
        {
            lastRackName = rackName;
            updateTitle();
        };
    }

    view.setVisible (! overviewShown);
    overview.setVisible (overviewShown);
    updateTitle();

    if (! isVisible())
        setVisible (true);
    if (isMinimised())
        setMinimised (false);
    toFront (true);
}

void RackWindow::showOverview (bool show)
{
    if (show && ! overviewShown)
        view.releaseEditor();
    overviewShown = show;
    view.setVisible (! show && view.getParentComponent() == content.get());
    overview.setVisible (show);
    if (show) { overview.resetMeters(); overview.update(); overview.showLayerOf (view.selectedRack); }
    else if (view.isVisible()) view.update();
    updateTitle();
}

void RackWindow::update()
{
    if (overviewShown) overview.update();
    else if (view.getParentComponent() == content.get()) view.update();
}

void RackWindow::detachView()
{
    if (view.getParentComponent() == content.get())
    {
        view.onTitleChanged = nullptr;
        content->removeChildComponent (&view);   // the view stays alive: it goes to the main window
    }
}

void RackWindow::grow (int dx, int dy)
{
    auto area = juce::Desktop::getInstance().getDisplays().getDisplayForRect (getScreenBounds()) != nullptr
                  ? juce::Desktop::getInstance().getDisplays().getDisplayForRect (getScreenBounds())->userArea
                  : getScreenBounds();
    auto b = getBounds();
    b.setSize (juce::jmin (area.getWidth(), b.getWidth() + dx + 8), juce::jmin (area.getHeight(), b.getHeight() + dy + 8));
    setBounds (b.constrainedWithin (area));
}

void RackWindow::closeButtonPressed()
{
    saveBounds();
    view.releaseEditor();   // the editor lives only while the view is shown
    setVisible (false);
    if (onClosed) onClosed();
}

} // namespace stagerack
