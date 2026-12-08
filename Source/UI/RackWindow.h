#pragma once

#include <JuceHeader.h>
#include "../Engine/Session.h"

namespace stagerack
{

class EditController;

/**
    Rack view (user request 2026-11-23, after SuperRack Performer's Rack window): one rack at a time,
    for the show and touch screens.

      ◀ rack ▶ header (tap the name = list of racks), BYPASS / WINDOW for the plugin shown, LOCK
      INPUT    routing, latency, meter, input trim, IN (rack on / bypass)
      PLUGINS  the 8 slots as cards: name ▾ (menu), IN (plugin on), picture of the editor, LTNC / CPU
      editor   the selected plugin's own editor, inside the window
      OUTPUT   routing, meter, fader, MUTE / SOLO
      Touch & Slide: one big control for the last control touched (also plugin knobs)

    Touch first: big targets, no hover, no modifier keys, long press = menus, double tap = 0 dB.
    LOCK = plugins can't be inserted, removed or replaced from here.
*/
class RackView final : public juce::Component
{
public:
    RackView (Session&, EditController&, juce::PropertiesFile& settings);
    ~RackView() override;

    /** Shows this rack (slot -1 = keep / the first plugin). */
    void showRack (int rackId, int slot = -1);

    /** ~30 Hz from the main timer, only while shown: meters, names, structure, the editor. */
    void update();

    /** Gives the embedded plugin editor back (window hidden); it comes back on the next update. */
    void releaseEditor();

    static inline bool locked = false;          // setting "liveLock"
    std::function<void (const juce::String&)> onTitleChanged;
    std::function<void()> onOverview;           // OVERVIEW: back to the racks
    std::function<void (int dx, int dy)> onNeedsSpace;   // a plugin editor bigger than the room it has

    void resized() override;
    void paint (juce::Graphics&) override;
    void lookAndFeelChanged() override;

    struct Levels { float in[2] {}, out[2] {}; };
    const Levels& levelsOf (int rackId);        // decayed peaks of the rack shown

    Session& session;
    EditController& edit;
    juce::PropertiesFile& settings;

    int selectedRack = -1;                      // rack id
    int selectedSlot = -1;                      // plugin shown in the editor area
    Rack* rack() const;

    struct SlideTarget;
    void bindSlide (std::function<float()> get, std::function<void (float)> set,
                    std::function<juce::String()> name, std::function<juce::String()> text,
                    std::function<void (bool)> gesture, const void* owner = nullptr);

    void openInsertBrowser (Rack&, int slot, juce::Component& anchor);
    void showSlotMenu (Rack&, int slot, juce::Component& anchor);
    void showRackList (juce::Component& anchor);
    void step (int delta);

    struct Parts;

private:
    std::unique_ptr<Parts> parts;
    Levels levels;
    int levelsRack = -1;
    int meteredRack = -1;                       // rack whose plugins are metered (Rack::slotMetersOn)
    void meterRack (int rackId);
    void editorOverflow (juce::Point<int>);

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RackView)
};

/**
    Overview for the second screen (user request 2026-11-23): the racks as "half rack" touch strips,
    in layers of 8, 12 or 16 (setting "overviewStrips"), in the same window as the Rack view.
    Tap a rack's name = its Rack view; tap a plugin = the Rack view on that plugin; the square on
    its left = plugin on/off; fader (double tap = 0 dB), MUTE / SOLO, IN / OUT meters.
    Layers: the buttons in the header, the arrows or a horizontal swipe on the strips.
*/
class LiveOverview final : public juce::Component
{
public:
    LiveOverview (Session&, EditController&);
    ~LiveOverview() override;

    static inline int stripsPerLayer = 8;       // 8, 12 or 16

    void update();                              // ~30 Hz while shown
    void resetMeters();                         // peaks held while hidden are not shown
    void showLayerOf (int rackId);              // the layer with this rack
    void stepLayer (int delta);
    void setLayer (int);
    int getLayer() const                        { return layer; }
    int numLayers() const;
    std::function<void (int rackId, int slot)> onOpenRack;
    std::function<void()> onRackView;           // RACK VIEW: back to the last rack

    void resized() override;
    void paint (juce::Graphics&) override;
    void lookAndFeelChanged() override;

    Session& session;
    EditController& edit;
    struct Strip;

private:
    juce::OwnedArray<Strip> strips;
    juce::OwnedArray<juce::TextButton> layerButtons;
    juce::TextButton rackViewButton { "RACK VIEW" };
    juce::TextButton prevLayer { juce::String::fromUTF8 ("\xe2\x97\x80") }, nextLayer { juce::String::fromUTF8 ("\xe2\x96\xb6") };
    juce::Rectangle<int> titleArea, layerTextArea;
    juce::Array<int> shownIds;
    int layer = 0, laidOutLayer = -1, laidOutPerLayer = -1;
    static int perLayer()                       { return juce::jlimit (4, 32, stripsPerLayer); }
    void syncStrips();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LiveOverview)
};

/**
    The second screen window (one for the whole app, reused, like SuperRack's Rack window): the
    Rack view or the Overview. The Rack view itself belongs to MainComponent: with "Second
    Screen" off it goes in the main window instead. In LIVE mode (setting "liveMode") opening a
    plugin from a rack slot shows the Rack view.
*/
class RackWindow final : public juce::DocumentWindow
{
public:
    RackWindow (RackView&, juce::PropertiesFile&);
    ~RackWindow() override;

    static inline bool liveMode = false;
    /** Set by MainComponent: the slots call it to open a plugin in LIVE mode. */
    static inline std::function<void (int rackId, int slot)> openRequest;

    void present();                             // takes the view, shows the window, brings it to the front
    void detachView();                          // gives the view back (it goes to the main window)
    void showOverview (bool);                   // the Overview page instead of the Rack view
    bool isOverviewShown() const                { return overviewShown; }
    void update();                              // ~30 Hz while visible
    void grow (int dx, int dy);                 // room for a big plugin editor, within the screen
    void closeButtonPressed() override;
    std::function<void()> onClosed;

    RackView& view;
    LiveOverview overview;

private:
    juce::PropertiesFile& settings;
    struct Content;
    std::unique_ptr<Content> content;
    bool overviewShown = false;
    juce::String lastRackName;
    void saveBounds();
    void updateTitle();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RackWindow)
};

} // namespace stagerack
