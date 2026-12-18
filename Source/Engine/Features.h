#pragma once

#include <JuceHeader.h>
#include <atomic>

/**
    Macro functions the user can switch off in SETTINGS > Features, for a simpler StageRack
   . A function that is off disappears from the top bar, the menus and
    the racks, AND stops acting: an automixer or edit groups the user can't see must never change
    the sound or the controls. What the session stores is kept as it is (switch it back on: all there).

    App settings (not per session): "feature_<key>" = bool, default on.
*/
namespace stagerack::features
{
    enum Feature { snapshots, automix, tempo, midi, editGroups, routing, liveView, trueBypass, autoRestart, showMode, isolation, numFeatures };

    inline std::atomic<bool> enabled[numFeatures] { true, true, true, true, true, true, true, true, true, true, false };

    /** Features that start switched off until proven (the saved setting still wins). */
    inline bool defaultOn (Feature f) noexcept   { return f != isolation; }

    inline bool has (Feature f) noexcept   { return enabled[f].load (std::memory_order_relaxed); }

    inline const char* key (Feature f)
    {
        static const char* k[numFeatures] = { "snapshots", "automix", "tempo", "midi", "editGroups", "routing", "liveView", "trueBypass", "autoRestart", "showMode", "isolation" };
        return k[f];
    }

    inline juce::String name (Feature f)
    {
        static const char* n[numFeatures] = { "Snapshots", "Automixer", "Tap tempo", "MIDI controllers", "Edit groups", "Buses and sends", "Live view", "True bypass", "Restart after a crash", "Show mode", "Plugin isolation" };
        return n[f];
    }

    inline juce::String description (Feature f)
    {
        static const char* d[numFeatures] = {
            "Snapshot list, recall from the top bar, arrows / space, MIDI Program Change and the next / previous CCs.",
            "Gain sharing between microphones (AUTOMIX, AM METERS, rack menu > Automix). Off = every rack at unity gain.",
            "Tap tempos in the top bar, the Tempo window, tap keys, tempo out (MIDI / OSC). Plugins still get the master tempo.",
            "MIDI MAP and the MIDI window: controllers, mappings, LEDs. Off = controllers are ignored (Program Change for snapshots still works).",
            "Racks that follow each other (GROUPS, rack menu > Edit group). Off = every rack on its own; Alt still edits the selected racks.",
            "Buses, sends, folders and outputs to a bus. Off = every rack goes straight to the device outputs, as without buses.",
            "LIVE mode, the Rack view and the second screen with the Overview. Off = plugins always open in their own window. Not stored in the sessions.",
            "A bypassed plugin stops completely and uses no CPU (10 ms fade). Off = it keeps running with its own bypass, as before 0.11.4: for a plugin that misbehaves when stopped (De-Feedback loses more callbacks). Not stored in the sessions.",
            "A helper reopens StageRack with the last session after a crash (SETTINGS > Crash restart). Off = no helper: a crashed app stays closed. Not stored in the sessions.",
            "Audio menu > Show Mode and SETTINGS > Show mode: no sleep, Time Machine, Wi-Fi. Off = the menu entry is gone and Show mode stops. Not stored in the sessions.",
            "Plugins in their own process (SETTINGS > Performance > Plugin isolation): a plugin that crashes does not stop the audio. Off by default, not proven yet. Off = everything in process, as before. Not stored in the sessions."
        };
        return d[f];
    }

    /** Saved in the sessions? (true bypass is a safety switch of this Mac, the Live view depends on its
        screens: no session turns them back on) */
    inline bool perSession (Feature f) noexcept   { return f != trueBypass && f != liveView && f != autoRestart && f != showMode && f != isolation; }

    inline void load (juce::PropertiesFile& settings)
    {
        for (int i = 0; i < numFeatures; ++i)
            enabled[i] = settings.getBoolValue (juce::String ("feature_") + key ((Feature) i), defaultOn ((Feature) i));
    }

    inline void save (juce::PropertiesFile& settings)
    {
        for (int i = 0; i < numFeatures; ++i)
            settings.setValue (juce::String ("feature_") + key ((Feature) i), has ((Feature) i));
    }
}
