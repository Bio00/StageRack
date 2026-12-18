#pragma once

#include "../Engine/AudioEngine.h"
#include "../Plugins/PluginManager.h"

namespace stagerack
{

/** Opens (or brings forward) the "Performance & latency test" window. tab: 0 performance, 1 latency, 2 history.
    Message thread. Everything it lets the user set is saved in the app's settings under "perfTest.*". */
void showPerformanceTestWindow (AudioEngine&, PluginManager&, int tab = 0);

/** Diagnostics: draws the three tabs to PNG files in `dir` (no device) and returns. */
void renderPerformanceTestWindow (AudioEngine&, PluginManager&, const juce::File& dir);

} // namespace stagerack
