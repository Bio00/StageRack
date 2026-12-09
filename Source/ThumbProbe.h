#pragma once

// "StageRack --thumb-probe <format> <id> [outDir]": why a plugin's mini view has no picture.
// Captures its editor in several ways and says which ones come out blank.
#include <JuceHeader.h>
#include "Plugins/PluginManager.h"
#include "Engine/Rack.h"
#include "UI/PluginThumbnail.h"

namespace stagerack
{

class ThumbProbe final : private juce::Timer
{
public:
    explicit ThumbProbe (const juce::StringArray& a) : args (a) {}

    int start()
    {
        const auto idx = args.indexOf ("--thumb-probe");
        PluginManager::addAllFormats (fm);
        juce::OwnedArray<juce::PluginDescription> found;
        for (auto* f : fm.getFormats())
            if (f->getName() == args[idx + 1])
                f->findAllTypesForFile (found, args[idx + 2]);
        if (found.isEmpty()) { std::cout << "plugin not found" << std::endl; return 1; }
        outDir = juce::File (args[idx + 3].isNotEmpty() ? args[idx + 3] : juce::File::getCurrentWorkingDirectory().getFullPathName());
        outDir.createDirectory();
        juce::String err;
        plugin = fm.createPluginInstance (*found[0], 48000.0, 64, err);
        if (plugin == nullptr) { std::cout << "create failed: " << err << std::endl; return 1; }
        name = plugin->getName();
        Rack::configurePlugin (*plugin, 48000.0, 64);
        plugin->prepareToPlay (48000.0, 64);
        startTimer (100);
        return 0;
    }

private:
    void save (const juce::String& tag, const juce::Image& img)
    {
        const bool blank = PluginThumbnails::looksBlank (img);
        std::cout << name << "  " << tag << ": " << (img.isValid() ? juce::String (img.getWidth()) + "x" + juce::String (img.getHeight()) : juce::String ("none"))
                  << (blank ? "  BLANK" : "  ok") << std::endl;
        if (img.isValid())
        {
            juce::FileOutputStream os (outDir.getChildFile (juce::File::createLegalFileName (name) + "-" + tag + ".png"));
            if (os.openedOk()) { os.setPosition (0); os.truncate(); juce::PNGImageFormat().writeImageToStream (img, os); }
        }
    }

    void timerCallback() override
    {
        ++tick;
        auto& th = PluginThumbnails::get();

        if (tick == 1)
            th.requestOffscreen (*plugin);                                       // what the app does
        else if (tick == 16)
        {
            save ("A-offscreen", th.find (plugin.get()).image);

            // B: opaque window, on screen, behind everything
            window = std::make_unique<juce::Component>();
            editor.reset (plugin->createEditorAndMakeActive());
            if (editor == nullptr) { std::cout << "no editor" << std::endl; std::_Exit (0); }
            window->addAndMakeVisible (editor.get());
            window->setSize (editor->getWidth(), editor->getHeight());
            window->addToDesktop (juce::ComponentPeer::windowIgnoresMouseClicks);
            window->setTopLeftPosition (40, 40);
            window->setVisible (true);
        }
        else if (tick == 26)
        {
            std::cout << "  layers: " << PluginThumbnails::describeLayers (*editor) << std::endl;
            save ("B-visible-cache", PluginThumbnails::renderForTests (*editor, 0));
            save ("C-visible-layer", PluginThumbnails::renderForTests (*editor, 1));
            save ("D-visible-window", PluginThumbnails::renderForTests (*editor, 2));
            window->setAlpha (0.0f);
        }
        else if (tick == 34)
        {
            save ("E-alpha0-window", PluginThumbnails::renderForTests (*editor, 2));
            window->setAlpha (1.0f);
            window->setTopLeftPosition (-30000, -30000);
        }
        else if (tick == 44)
        {
            std::cout << "  window at " << window->getScreenPosition().toString() << std::endl;
            save ("G-offscreen-opaque-window", PluginThumbnails::renderForTests (*editor, 2));
            window->setTopLeftPosition (40, 40);
            window->setAlpha (0.01f);
        }
        else if (tick == 54)
        {
            save ("H-alpha001-window", PluginThumbnails::renderForTests (*editor, 2));
            editor = nullptr;
            window = nullptr;
            std::fflush (nullptr);
            std::_Exit (0);
        }
    }

    juce::StringArray args;
    juce::AudioPluginFormatManager fm;
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    std::unique_ptr<juce::Component> window;
    std::unique_ptr<juce::AudioProcessorEditor> editor;
    juce::File outDir;
    juce::String name;
    int tick = 0;
};

} // namespace stagerack
