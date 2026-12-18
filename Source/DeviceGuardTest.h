#pragma once

#include "Engine/DeviceGuard.h"
#include "Engine/CoreAudioProbe.h"
#include <iostream>

namespace stagerack
{

/** "StageRack --device-guard-test": DeviceGuard with the real CoreAudio devices (outputs stay
    silent: no racks). Drives itself on the message loop, exits with _Exit. */
class DeviceGuardTest final : private juce::Timer
{
public:
    int start()
    {
        if (! coreaudio::waitUntilReady (5000)) { std::cout << "CoreAudio not ready" << std::endl; return 1; }
        next();
        return 0;
    }

private:
    void check (bool ok, const juce::String& what)
    {
        std::cout << (ok ? "  PASS  " : "  FAIL  ") << what << std::endl;
        failures += ok ? 0 : 1;
    }

    juce::String builtInOutput()
    {
        juce::AudioDeviceManager dm;
        dm.initialise (0, 2, nullptr, true);
        for (auto* t : dm.getAvailableDeviceTypes())
            for (auto& n : t->getDeviceNames (false))
                if (coreaudio::isBuiltInDevice (n.toRawUTF8()))
                    return n;
        return {};
    }

    void next()
    {
        guard = nullptr;
        engine = nullptr;
        ++step;
        engine = std::make_unique<AudioEngine>();

        if (step == 1)
        {
            // the chosen interface is not connected: nothing opens, status waits for it
            auto xml = std::make_unique<juce::XmlElement> ("DEVICESETUP");
            xml->setAttribute ("deviceType", "CoreAudio");
            xml->setAttribute ("audioOutputDeviceName", "StageRack Test Interface");
            xml->setAttribute ("audioInputDeviceName", "StageRack Test Interface");
            guard = std::make_unique<DeviceGuard> (*engine, std::move (xml));
        }
        else if (step == 2)
        {
            // first run, no choice saved: the default (built-in) device is closed and the user asked
            guard = std::make_unique<DeviceGuard> (*engine, nullptr);
            guard->askUseBuiltIn = [this] (std::function<void (bool)>) { ++asked; };
        }
        else if (step == 3)
        {
            // built-in speakers chosen explicitly: used, outputs not blocked
            speakers = builtInOutput();
            auto xml = std::make_unique<juce::XmlElement> ("DEVICESETUP");
            xml->setAttribute ("deviceType", "CoreAudio");
            xml->setAttribute ("audioOutputDeviceName", speakers);
            xml->setAttribute ("audioInputDeviceName", "");
            guard = std::make_unique<DeviceGuard> (*engine, std::move (xml));
        }
        else if (step == 4)
        {
            // the chosen device stops (closed without the user): reopened by itself
            auto xml = std::make_unique<juce::XmlElement> ("DEVICESETUP");
            xml->setAttribute ("deviceType", "CoreAudio");
            xml->setAttribute ("audioOutputDeviceName", speakers);
            xml->setAttribute ("audioInputDeviceName", "");
            guard = std::make_unique<DeviceGuard> (*engine, std::move (xml));
            guard->start();
            engine->getDeviceManager().closeAudioDevice();
            startTimer (5000);
            return;
        }
        else if (step >= 5 && step <= 8)
        {
            // audio held after a crash loop (hold / requestDevice / startNow) and "reopen by itself" off
            auto xml = std::make_unique<juce::XmlElement> ("DEVICESETUP");
            xml->setAttribute ("deviceType", "CoreAudio");
            xml->setAttribute ("audioOutputDeviceName", speakers);
            xml->setAttribute ("audioInputDeviceName", "");
            guard = std::make_unique<DeviceGuard> (*engine, std::make_unique<juce::XmlElement> (*xml));

            if (step == 5)      guard->hold ("held");
            else if (step == 6) { guard->hold ("held"); heldRequest = speakers.isEmpty() ? true : guard->requestDevice (*xml); }
            else if (step == 7) { guard->hold ("held"); guard->startNow(); }
            else
            {
                guard->setAutoReopen (false);
                guard->start();
                engine->getDeviceManager().closeAudioDevice();   // the interface "disappears" and is there again
            }

            startTimer (step == 8 ? 5000 : 1500);
            return;
        }
        else
        {
            std::cout << (failures == 0 ? "ALL PASSED" : juce::String (failures) + " FAILED") << std::endl;
            std::fflush (nullptr);
            std::_Exit (failures == 0 ? 0 : 1);
        }

        guard->start();
        startTimer (1500);   // let the async change messages arrive
    }

    void timerCallback() override
    {
        stopTimer();
        auto* dev = engine->getDeviceManager().getCurrentAudioDevice();

        if (step == 1)
            check (dev == nullptr && guard->getStatus().startsWith ("Waiting for StageRack Test Interface"),
                   "missing interface: no fallback device, status \"" + guard->getStatus() + "\"");
        else if (step == 2)
        {
            // the first-run question exists only when a system default (input or output) is built-in;
            // otherwise (a display, an interface) the guard rightly stays quiet
            juce::AudioDeviceManager probe;
            probe.initialise (64, 64, nullptr, true);   // inputs too: a built-in mic counts
            const auto s = probe.getAudioDeviceSetup();
            const bool defaultIsBuiltIn = DeviceGuard::involvesBuiltIn (s);
            probe.closeAudioDevice();

            if (defaultIsBuiltIn)
                check (dev == nullptr && asked == 1 && guard->getStatus().isNotEmpty(),
                       "no choice yet: built-in default closed, user asked once (" + juce::String (asked) + ")");
            else
                check (asked == 0, "no choice yet: system default is not built-in (" + s.inputDeviceName + " / " + s.outputDeviceName + "), no question (skipped)");
        }
        else if (step == 3)
            check (speakers.isEmpty() || (dev != nullptr && ! engine->outputsBlocked && guard->getStatus().isEmpty()),
                   "built-in chosen explicitly (" + speakers + "): open, outputs allowed");
        else if (step == 4)
            check (speakers.isEmpty() || (dev != nullptr && guard->getStatus().isEmpty()), "device closed by itself: reopened");
        else if (step == 5)
            check (dev == nullptr && guard->isHeld() && guard->canStartNow() && guard->getStatus() == "held", "hold: nothing opens, status says why");
        else if (step == 6)
            check (dev == nullptr && heldRequest && guard->isHeld(), "hold: a session's device is remembered, not opened");
        else if (step == 7)
            check (speakers.isEmpty() || (dev != nullptr && ! guard->isHeld() && guard->getStatus().isEmpty()), "startNow: leaves the hold and opens the device");
        else if (step == 8)
        {
            const bool stayed = dev == nullptr && guard->canStartNow() && guard->getStatus().isNotEmpty();
            guard->startNow();
            check (speakers.isEmpty() || stayed, "auto reopen off: stays closed, status \"" + guard->getStatus() + "\"");
            check (speakers.isEmpty() || engine->getDeviceManager().getCurrentAudioDevice() != nullptr, "auto reopen off: startNow reopens it");
        }

        next();
    }

    std::unique_ptr<AudioEngine> engine;
    std::unique_ptr<DeviceGuard> guard;
    juce::String speakers;
    int step = 0, failures = 0, asked = 0;
    bool heldRequest = false;
};

} // namespace stagerack
