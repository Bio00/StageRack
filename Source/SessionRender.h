#pragma once
// --render-session <file.stagerack> <dir> [--height 860] [--seconds 60]
// Draws the racks of a real session (real plugins, no audio device) in vertical strips, at the
// sizes saved in the session, dark and light: session-<dark|light>.png. For checking layouts with
// the user's own sessions (thin racks, many plugins and sends). Never writes the session.
// Exits with _Exit (plugins are not destroyed).
// --live [--width 1440] [--strips 8|12|16]: the Rack window instead, on the rack with most plugins
// (live-rack-<dark|light>.png), after 4 s of offscreen captures for the plugin pictures.
#include <JuceHeader.h>
#include "Engine/Session.h"
#include "Plugins/PluginManager.h"
#include "UI/RackComponent.h"
#include "UI/PluginThumbnail.h"
#include "UI/EditController.h"
#include "UI/Theme.h"
#include "UI/RackWindow.h"

namespace stagerack
{

class SessionRender final : private juce::Timer
{
public:
    explicit SessionRender (const juce::StringArray& a) : args (a) {}

    int start()
    {
        const auto at = args.indexOf ("--render-session");
        file = juce::File (args[at + 1]);
        dir = juce::File (args[at + 2]);
        if (const auto i = args.indexOf ("--height"); i >= 0) height = args[i + 1].getIntValue();
        if (const auto i = args.indexOf ("--seconds"); i >= 0) seconds = args[i + 1].getIntValue();
        if (const auto i = args.indexOf ("--width"); i >= 0) width = args[i + 1].getIntValue();
        live = args.contains ("--live");
        dir.createDirectory();

        auto xml = juce::XmlDocument::parse (file);
        if (xml == nullptr) { std::cout << "cannot read " << file.getFullPathName() << std::endl; return 1; }

        engine.prepare (48000.0, 64, {});
        session.loadFromTree (juce::ValueTree::fromXml (*xml), file, false);
        startTimer (250);
        return 0;
    }

private:
    void timerCallback() override
    {
        if (session.getPendingLoads() > 0 && ++ticks < seconds * 4)
            return;

        if (live && warm < 16)   // pictures of the plugin editors (offscreen captures need the message loop)
        {
            if (warm++ == 0)
                for (int i = 0; i < engine.getNumRacks(); ++i)
                    for (int n = 0; n < Rack::maxSlots; ++n)
                        if (auto* p = engine.getRack (i).getPlugin (n))
                            PluginThumbnails::get().requestOffscreen (*p);
            return;
        }

        stopTimer();

        if (live)
        {
            renderLive();
            std::_Exit (0);
        }

        for (bool light : { false, true })
        {
            theme::setLight (light);
            theme::LookAndFeel lnf;
            juce::LookAndFeel::setDefaultLookAndFeel (&lnf);

            juce::Component window;
            juce::OwnedArray<RackComponent> comps;
            int x = 0;

            for (int i = 0; i < engine.getNumRacks(); ++i)
            {
                if (session.isHiddenInFolder (engine.getRack (i)))
                    continue;

                auto* rc = comps.add (new RackComponent (session, edit, engine.getRack (i), i));
                rc->setVertical (true);
                const int w = rc->getPreferredLength();
                rc->setBounds (x, 0, w, height);
                x += w + 6;
            }

            window.setBounds (-30000, 0, juce::jmax (1, x), height);   // on the desktop, off screen: slots only update while showing
            window.addToDesktop (juce::ComponentPeer::windowIsTemporary);
            window.setVisible (true);
            for (auto* rc : comps)
            {
                window.addAndMakeVisible (rc);
                rc->refresh();
                rc->resized();
                for (int k = 0; k < 3; ++k) rc->updateMeters();   // slots build their rows on the stats tick
            }

            juce::Image img (juce::Image::ARGB, window.getWidth(), height, true);
            juce::Graphics g (img);
            g.fillAll (theme::bg);
            window.paintEntireComponent (g, true);
            juce::PNGImageFormat png;
            juce::FileOutputStream os (dir.getChildFile (juce::String ("session-") + (light ? "light.png" : "dark.png")));
            os.setPosition (0); os.truncate();
            png.writeImageToStream (img, os);
            juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        }

        std::cout << "rendered " << engine.getNumRacks() << " racks to " << dir.getFullPathName() << std::endl;
        std::_Exit (0);
    }

    void renderLive()
    {
        for (bool light : { false, true })
        {
            theme::setLight (light);
            theme::LookAndFeel lnf;
            juce::LookAndFeel::setDefaultLookAndFeel (&lnf);

            juce::Component window;
            window.setBounds (-30000, 0, width, height);
            window.addToDesktop (juce::ComponentPeer::windowIsTemporary);
            window.setVisible (true);

            auto view = std::make_unique<RackView> (session, edit, plugins.getSettings());
            window.addAndMakeVisible (*view);
            view->setBounds (window.getLocalBounds());

            // the rack with the most plugins
            int best = engine.getNumRacks() > 0 ? engine.getRack (0).getId() : -1, most = -1;
            for (int i = 0; i < engine.getNumRacks(); ++i)
                if (engine.getRack (i).getNumPlugins() > most)
                {
                    most = engine.getRack (i).getNumPlugins();
                    best = engine.getRack (i).getId();
                }

            view->showRack (best);
            for (int k = 0; k < 3; ++k) view->update();


            juce::Image img (juce::Image::ARGB, width, height, true);
            {
                juce::Graphics g (img);
                g.fillAll (theme::bg);
                window.paintEntireComponent (g, true);
            }
            juce::PNGImageFormat png;
            juce::FileOutputStream os (dir.getChildFile (juce::String ("live-rack") + (light ? "-light.png" : "-dark.png")));
            os.setPosition (0); os.truncate();
            png.writeImageToStream (img, os);

            view->releaseEditor();
            view = nullptr;

            {   // the second screen's Overview
                if (args.contains ("--strips"))
                    LiveOverview::stripsPerLayer = args[args.indexOf ("--strips") + 1].getIntValue();
                LiveOverview ov (session, edit);
                window.addAndMakeVisible (ov);
                ov.setBounds (window.getLocalBounds());
                for (int k = 0; k < 3; ++k) ov.update();
                juce::Image oimg (juce::Image::ARGB, width, height, true);
                {
                    juce::Graphics g (oimg);
                    g.fillAll (theme::bg);
                    window.paintEntireComponent (g, true);
                }
                juce::FileOutputStream oos (dir.getChildFile (juce::String ("live-overview") + (light ? "-light.png" : "-dark.png")));
                oos.setPosition (0); oos.truncate();
                png.writeImageToStream (oimg, oos);
            }
            juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
        }

        std::cout << "rendered the rack window of " << engine.getNumRacks() << " racks to " << dir.getFullPathName() << std::endl;
    }

    const juce::StringArray args;
    juce::File file, dir;
    int height = 860, seconds = 60, ticks = 0, width = 1440, warm = 0;
    bool live = false;

    AudioEngine engine;
    PluginManager plugins;
    Session session { engine, plugins };
    EditController edit { session };
};

} // namespace stagerack
