#include "PerformanceTestWindow.h"
#include "Theme.h"
#include "../Engine/PerfTest.h"

namespace stagerack
{
namespace
{

//==============================================================================
/** Settings of the window, saved in the app's settings file under "perfTest.*". */
struct Cfg
{
    explicit Cfg (PluginManager& p) : pm (p) {}

    int getInt (const char* k, int def) const        { return pm.getSettings().getIntValue (juce::String ("perfTest.") + k, def); }
    double getDouble (const char* k, double def) const { return pm.getSettings().getDoubleValue (juce::String ("perfTest.") + k, def); }
    bool getBool (const char* k, bool def) const     { return pm.getSettings().getBoolValue (juce::String ("perfTest.") + k, def); }
    juce::String getString (const char* k, const juce::String& def = {}) const { return pm.getSettings().getValue (juce::String ("perfTest.") + k, def); }
    void set (const char* k, int v)                  { pm.getSettings().setValue (juce::String ("perfTest.") + k, v); }
    void set (const char* k, double v)               { pm.getSettings().setValue (juce::String ("perfTest.") + k, v); }
    void set (const char* k, bool v)                 { pm.getSettings().setValue (juce::String ("perfTest.") + k, v); }
    void set (const char* k, const juce::String& v)  { pm.getSettings().setValue (juce::String ("perfTest.") + k, v); }

    juce::File reportsFolder() const
    {
        const auto s = getString ("reportsFolder");
        return s.isEmpty() ? perf::defaultReportsFolder() : juce::File (s);
    }

    PluginManager& pm;
};

//==============================================================================
/** Label + control rows and section headers, laid out for a width. */
class Form final : public juce::Component
{
public:
    struct Row
    {
        juce::Label label;
        juce::Component* control = nullptr;
        bool header = false, visible = true;
        int height = 26;
        int labelWidth = 150;
        int controlWidth = 0;    // 0 = the rest of the row
    };

    Row& header (const juce::String& text)
    {
        auto& r = addRow (text, nullptr);
        r.header = true;
        r.label.setFont (theme::font (12.5f, true));
        r.label.setColour (juce::Label::textColourId, theme::accent);
        r.height = 24;
        return r;
    }

    Row& addRow (const juce::String& text, juce::Component* c, const juce::String& tip = {})
    {
        auto r = std::make_unique<Row>();
        r->label.setText (text, juce::dontSendNotification);
        r->label.setFont (theme::font (13.0f));
        r->label.setColour (juce::Label::textColourId, theme::text);
        r->label.setTooltip (tip);
        r->control = c;
        addAndMakeVisible (r->label);

        if (c != nullptr)
        {
            addAndMakeVisible (*c);
            if (tip.isNotEmpty())
                if (auto* t = dynamic_cast<juce::SettableTooltipClient*> (c))
                    t->setTooltip (tip);
        }

        rows.push_back (std::move (r));
        return *rows.back();
    }

    /** A control that takes the whole row (a toggle, a button). */
    Row& addWide (juce::Component& c, int h = 26)
    {
        auto& r = addRow ({}, &c);
        r.labelWidth = 0;
        r.height = h;
        return r;
    }

    void showRow (Row& r, bool v)
    {
        r.visible = v;
        r.label.setVisible (v);
        if (r.control != nullptr) r.control->setVisible (v);
    }

    int layoutFor (int w)
    {
        int y = 4;

        for (auto& r : rows)
        {
            if (! r->visible)
                continue;

            if (r->header)
            {
                y += 6;
                r->label.setBounds (0, y, w, r->height);
            }
            else
            {
                auto b = juce::Rectangle<int> (0, y, w, r->height);
                if (r->labelWidth > 0)
                    r->label.setBounds (b.removeFromLeft (r->labelWidth));
                else
                    r->label.setBounds (0, 0, 0, 0);

                if (r->control != nullptr)
                    r->control->setBounds (r->controlWidth > 0 ? b.removeFromLeft (r->controlWidth) : b);
            }

            y += r->height + 4;
        }

        setSize (w, y + 8);
        return y + 8;
    }

    std::vector<std::unique_ptr<Row>> rows;
};

//==============================================================================
juce::String msText (double ms, int dec = 3) { return juce::String (ms, dec) + " ms"; }

juce::Colour verdictColour (perf::Verdict v)
{
    return v == perf::Verdict::ok ? theme::green : v == perf::Verdict::limit ? theme::amber : theme::red;
}

void drawWrapped (juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area, float size, juce::Colour c)
{
    juce::AttributedString s;
    s.setJustification (juce::Justification::topLeft);
    s.append (text, theme::font (size), c);
    s.draw (g, area);
}

//==============================================================================
/** The result of a performance test: verdict, numbers, histogram of the callback times, threads. */
class PerfResultView final : public juce::Component
{
public:
    void setResult (const perf::Result& r) { result = r; has = true; repaint(); }
    void clear() { has = false; repaint(); }
    const perf::Result& get() const { return result; }
    bool hasResult() const { return has; }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::panel);
        auto b = getLocalBounds().reduced (14, 10);

        if (! has)
        {
            drawWrapped (g, "No result yet.\n\nThe test puts the app in a silent measuring state: the racks of the open session run on the real device with test noise at their inputs, the outputs are muted, and every callback is timed against the buffer.",
                         b.toFloat(), 13.0f, theme::textDim);
            return;
        }

        auto& r = result;
        auto head = b.removeFromTop (44);
        const auto col = verdictColour (r.verdict);
        g.setColour (col.withAlpha (0.18f));
        g.fillRoundedRectangle (head.toFloat(), 8.0f);
        g.setColour (col);
        g.fillRoundedRectangle (head.removeFromLeft (6).toFloat(), 3.0f);
        g.setFont (theme::font (20.0f, true));
        g.drawText (perf::verdictName (r.verdict), head.withTrimmedLeft (10).removeFromLeft (190), juce::Justification::centredLeft);
        g.setColour (theme::text);
        g.setFont (theme::font (13.0f));
        g.setFont (theme::font (12.0f));
        g.drawFittedText (r.source + "\n" + r.device + "  " + juce::String (r.bufferSamples) + " smp @ " + juce::String (r.sampleRate / 1000.0, 1) + " kHz",
                          head.withTrimmedLeft (190).reduced (4, 2), juce::Justification::centredRight, 2, 1.0f);

        b.removeFromTop (8);
        const int adviceH = 64;
        drawWrapped (g, r.advice, b.removeFromTop (adviceH).toFloat(), 13.0f, theme::text);

        // numbers in two columns
        auto nums = b.removeFromTop (118);
        const auto left = nums.removeFromLeft (nums.getWidth() / 2);
        auto line = [&] (juce::Rectangle<int> area, int row, const juce::String& k, const juce::String& v, juce::Colour c = theme::text)
        {
            auto rr = area.withY (area.getY() + row * 19).withHeight (19);
            g.setColour (theme::textDim);
            g.setFont (theme::font (12.0f));
            g.drawText (k, rr.removeFromLeft (118), juce::Justification::centredLeft);
            g.setColour (c);
            g.setFont (theme::font (12.5f, true));
            g.drawText (v, rr, juce::Justification::centredLeft);
        };

        const auto warn = [&] (double pct, double lim) { return pct > lim ? theme::amber : theme::text; };
        line (left, 0, "Buffer budget", msText (r.budgetMs, 3));
        line (left, 1, "Callback average", msText (r.avgMs) + "  (" + juce::String (r.loadPct(), 1) + "%)");
        line (left, 2, "Median", msText (r.p50Ms));
        line (left, 3, "99th percentile", msText (r.p99Ms) + "  (" + juce::String (r.p99Pct(), 0) + "%)", warn (r.p99Pct(), r.thresholds.p99WarnPct));
        line (left, 4, "Worst", msText (r.worstMs) + "  (" + juce::String (r.worstPct(), 0) + "%)", warn (r.worstPct(), r.thresholds.worstWarnPct));
        line (left, 5, "Margin", juce::String (r.marginPct(), 0) + "%", r.marginPct() < 100.0 - r.thresholds.worstWarnPct ? theme::amber : theme::text);
        line (nums, 0, "Callbacks", juce::String (r.callbacks) + " in " + juce::String (r.seconds, 0) + " s");
        line (nums, 1, "Over budget", juce::String (r.late), r.late > r.thresholds.lateTolerated ? theme::red : theme::green);
        line (nums, 2, "Racks", r.plugin.isNotEmpty() ? juce::String (r.racks) + " x " + juce::String (r.perRack) + " " + r.plugin : juce::String (r.racks));
        line (nums, 3, "Threads", (r.workers > 0 ? juce::String (r.workers + 1) + " (" + juce::String (r.workers) + " workers)" : juce::String ("1")) + (r.workgroup ? ", workgroup" : ", no workgroup"));
        line (nums, 4, "Inputs", r.realInputs ? "real" : "test noise");
        if (r.kind == "session")
            line (nums, 5, "Engine counters", "late " + juce::String (r.engineLate) + "  skipped " + juce::String (r.skipped) + "  silent " + juce::String (r.silent),
                  r.skipped > 0 ? theme::red : theme::text);

        b.removeFromTop (6);

        // histogram of the callback times (0-150% of the budget), log-ish height so rare late ones show
        auto hist = b.removeFromTop (92);
        g.setColour (theme::well);
        g.fillRoundedRectangle (hist.toFloat(), 5.0f);
        auto plot = hist.reduced (8, 6);
        plot.removeFromBottom (14);
        int maxN = 1;
        for (auto n : r.hist) maxN = juce::jmax (maxN, n);
        const float bw = (float) plot.getWidth() / (float) perf::histBins;

        for (int i = 0; i < (int) r.hist.size(); ++i)
        {
            if (r.hist[(size_t) i] == 0)
                continue;
            const auto h = (float) plot.getHeight() * (0.12f + 0.88f * (float) std::log1p ((double) r.hist[(size_t) i]) / (float) std::log1p ((double) maxN));
            g.setColour (i * 5 >= 100 ? theme::red : i * 5 >= r.thresholds.worstWarnPct ? theme::amber : theme::accent);
            g.fillRect ((float) plot.getX() + bw * (float) i + 1.0f, (float) plot.getBottom() - h, bw - 2.0f, h);
        }

        const float x100 = (float) plot.getX() + bw * (100.0f / 5.0f);
        g.setColour (theme::red.withAlpha (0.8f));
        g.drawVerticalLine ((int) x100, (float) plot.getY(), (float) plot.getBottom());
        g.setColour (theme::textDim);
        g.setFont (theme::font (10.5f));
        g.drawText ("0", plot.getX(), plot.getBottom() + 1, 30, 12, juce::Justification::left);
        g.drawText ("buffer (100%)", (int) x100 - 80, plot.getBottom() + 1, 76, 12, juce::Justification::right);
        g.drawText ("callback time / budget, count (log)", plot.getX() + 40, plot.getBottom() + 1, juce::jmax (40, (int) x100 - plot.getX() - 130), 12, juce::Justification::left);

        b.removeFromTop (8);

        // CPU per thread
        g.setColour (theme::textDim);
        g.setFont (theme::font (11.5f, true));
        g.drawText ("CPU PER THREAD  (% of a core)", b.removeFromTop (16), juce::Justification::centredLeft);
        const int shown = juce::jmin ((int) r.threads.size(), juce::jmax (0, b.getHeight() / 17));

        for (int i = 0; i < shown; ++i)
        {
            auto row = b.removeFromTop (17);
            const auto& t = r.threads[(size_t) i];
            g.setColour (theme::text);
            g.setFont (theme::font (11.5f));
            g.drawText (t.name, row.removeFromLeft (210), juce::Justification::centredLeft, true);
            auto bar = row.removeFromLeft (row.getWidth() - 56).reduced (0, 4);
            g.setColour (theme::well);
            g.fillRoundedRectangle (bar.toFloat(), 3.0f);
            g.setColour (t.cpuPct > 85 ? theme::amber : theme::accent);
            g.fillRoundedRectangle (bar.withWidth ((int) ((float) bar.getWidth() * (float) juce::jmin (1.0, t.cpuPct / 100.0))).toFloat(), 3.0f);
            g.setColour (theme::textDim);
            g.drawText (juce::String (t.cpuPct, 0) + "%", row, juce::Justification::centredRight);
        }
    }

private:
    perf::Result result;
    bool has = false;
};

//==============================================================================
/** The result of a latency test: the numbers and a bar that shows where the time goes. */
class LatencyResultView final : public juce::Component
{
public:
    void setResult (const perf::LatencyResult& r) { result = r; has = true; repaint(); }
    void clear() { has = false; repaint(); }
    const perf::LatencyResult& get() const { return result; }
    bool hasResult() const { return has; }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (theme::panel);
        auto b = getLocalBounds().reduced (14, 10);

        if (! has)
        {
            drawWrapped (g, "No result yet.\n\nLoopback: the test plays a signal on one output, you connect it with a cable to one input (or use the interface's loopback), and the app finds when it comes back. "
                            "Inside the engine: a signal is sent into the input of one rack and found at its output, with no cable: that is what the plugins' latency and the compensation add.",
                         b.toFloat(), 13.0f, theme::textDim);
            return;
        }

        auto& r = result;

        if (r.error.isNotEmpty())
        {
            g.setColour (theme::red.withAlpha (0.18f));
            g.fillRoundedRectangle (b.removeFromTop (40).toFloat(), 8.0f);
            g.setColour (theme::red);
            g.setFont (theme::font (18.0f, true));
            g.drawText ("FAILED", b.getX() + 14, b.getY() - 40, 200, 40, juce::Justification::centredLeft);
            b.removeFromTop (8);
            drawWrapped (g, r.error, b.removeFromTop (110).toFloat(), 13.0f, theme::text);
            return;
        }

        const auto total = r.totalSamples();
        auto head = b.removeFromTop (54);
        g.setColour (theme::accent.withAlpha (0.16f));
        g.fillRoundedRectangle (head.toFloat(), 8.0f);
        g.setColour (theme::accent);
        g.setFont (theme::font (24.0f, true));
        const auto big = r.loopMeasured && r.rackMeasured ? total : (r.loopMeasured ? r.loopMedian : r.rackMedian);
        g.drawText (juce::String (r.ms (big), 2) + " ms", head.withTrimmedLeft (14).removeFromLeft (160), juce::Justification::centredLeft);
        g.setColour (theme::text);
        g.setFont (theme::font (13.0f));
        g.drawText (juce::String (big) + " samples  \xc2\xb7  "
                        + (r.loopMeasured && r.rackMeasured ? "loopback + rack \"" + r.rackName + "\"" : r.loopMeasured ? juce::String ("loopback round trip") : "rack \"" + r.rackName + "\" inside the engine"),
                    head.withTrimmedLeft (180), juce::Justification::centredLeft);

        b.removeFromTop (10);
        g.setColour (theme::textDim);
        g.setFont (theme::font (12.0f));
        g.drawText (r.device + "  \xc2\xb7  buffer " + juce::String (r.bufferSamples) + " smp (" + juce::String (r.ms (r.bufferSamples), 2) + " ms)  \xc2\xb7  "
                        + juce::String (r.sampleRate / 1000.0, 1) + " kHz  \xc2\xb7  " + r.signal + " x" + juce::String (r.reps),
                    b.removeFromTop (18), juce::Justification::centredLeft);
        b.removeFromTop (8);

        // stacked bar: driver input, driver output, what the driver does not report, the rack
        struct Seg { juce::String name; int samples; juce::Colour c; };
        std::vector<Seg> segs;

        if (r.loopMeasured)
        {
            segs.push_back ({ "Input (driver)", r.deviceInLatency, theme::accent });
            segs.push_back ({ "Output (driver)", r.deviceOutLatency, juce::Colour (0xff7b6cff) });
            segs.push_back ({ "Buffers / converters", juce::jmax (0, r.remainder()), theme::amber });
        }
        if (r.rackMeasured)
            segs.push_back ({ "Rack plugins + compensation", r.rackMedian, theme::green });

        int sum = 0;
        for (auto& s : segs) sum += s.samples;
        auto bar = b.removeFromTop (26);
        g.setColour (theme::well);
        g.fillRoundedRectangle (bar.toFloat(), 5.0f);
        float x = (float) bar.getX();

        for (auto& s : segs)
        {
            const auto w = sum > 0 ? (float) bar.getWidth() * (float) s.samples / (float) sum : 0.0f;
            g.setColour (s.c);
            g.fillRect (x, (float) bar.getY() + 2.0f, juce::jmax (0.0f, w - 1.0f), (float) bar.getHeight() - 4.0f);
            x += w;
        }

        b.removeFromTop (8);

        for (auto& s : segs)
        {
            auto row = b.removeFromTop (19);
            g.setColour (s.c);
            g.fillRoundedRectangle (row.removeFromLeft (12).reduced (0, 4).toFloat(), 2.0f);
            row.removeFromLeft (8);
            g.setColour (theme::text);
            g.setFont (theme::font (12.5f));
            g.drawText (s.name, row.removeFromLeft (190), juce::Justification::centredLeft);
            g.setFont (theme::font (12.5f, true));
            g.drawText (juce::String (s.samples) + " smp  =  " + juce::String (r.ms (s.samples), 2) + " ms", row, juce::Justification::centredLeft);
        }

        b.removeFromTop (12);
        auto detail = [&] (const juce::String& k, const juce::String& v)
        {
            auto row = b.removeFromTop (19);
            g.setColour (theme::textDim);
            g.setFont (theme::font (12.0f));
            g.drawText (k, row.removeFromLeft (190), juce::Justification::centredLeft);
            g.setColour (theme::text);
            g.setFont (theme::font (12.5f));
            g.drawText (v, row, juce::Justification::centredLeft);
        };

        if (r.loopMeasured)
        {
            detail ("Loopback", r.loopOut + "  \xe2\x86\x92  " + r.loopIn);
            detail ("  round trip", perf::samplesMs (r, r.loopMedian) + "   (min " + juce::String (r.loopMin) + ", max " + juce::String (r.loopMax) + ")");
            detail ("  confidence", juce::String (r.loopConfidence, 0) + "  (above 8 is a real signal)");
            detail ("  left after the driver's figures", juce::String (r.remainder()) + " smp = " + juce::String (r.bufferSamples > 0 ? (double) r.remainder() / r.bufferSamples : 0.0, 2) + " buffers");
        }
        if (r.rackMeasured)
        {
            detail ("Inside the engine", "\"" + r.rackName + "\"  " + perf::samplesMs (r, r.rackMedian) + "   (min " + juce::String (r.rackMin) + ", max " + juce::String (r.rackMax) + ")");
            detail ("  plugins report", perf::samplesMs (r, r.rackPluginLatency));
            detail ("  rack total (with compensation)", perf::samplesMs (r, r.rackReportedTotal));
        }
        if (r.loopMeasured && r.rackMeasured)
            detail ("Input to output of that rack", perf::samplesMs (r, total));
    }

private:
    perf::LatencyResult result;
    bool has = false;
};

//==============================================================================
juce::String historyLine (const juce::var& v)
{
    const auto when = perf::formatTime ((juce::int64) v.getProperty ("whenMs", 0));

    if (v.getProperty ("type", {}).toString() == "latency")
    {
        const auto r = perf::latencyFromVar (v);
        if (r.error.isNotEmpty())
            return when + "   Latency   failed";
        return when + "   Latency   " + juce::String (r.ms (r.totalSamples() > 0 ? r.totalSamples() : r.loopMedian), 2) + " ms   "
               + (r.loopMeasured ? "loop " : "") + (r.rackMeasured ? "rack " : "") + "   buf " + juce::String (r.bufferSamples);
    }

    const auto r = perf::fromVar (v);
    return when + "   " + juce::String (perf::verdictName (r.verdict)).paddedRight (' ', 13) + "   " + juce::String (r.racks) + " racks"
           + (r.plugin.isNotEmpty() ? " x " + juce::String (r.perRack) + " " + r.plugin : juce::String()) + "   buf " + juce::String (r.bufferSamples)
           + "   worst " + juce::String (r.worstPct(), 0) + "%";
}

//==============================================================================
/** Report and history helpers shared by the two tabs. */
struct Reporter
{
    Reporter (PluginManager& p) : pm (p), cfg (p) {}

    void store (const juce::var& v, const juce::String& text, const juce::String& stem)
    {
        auto h = perf::loadHistory (PluginManager::getDataDirectory());
        h.add (v);
        perf::saveHistory (PluginManager::getDataDirectory(), h);

        if (cfg.getBool ("autoSave", true))
            lastReport = perf::writeReport (cfg.reportsFolder(), stem, text, v, cfg.getInt ("reportFormat", 0));
        else
            lastReport = juce::File();
    }

    PluginManager& pm;
    Cfg cfg;
    juce::File lastReport;
};

//==============================================================================
class ReportOptions
{
public:
    ReportOptions (PluginManager& pm, Form& form) : cfg (pm)
    {
        form.header ("SAFETY");
        busyToggle.setButtonText ("Measure even if another audio app is running");
        busyToggle.setTooltip ("By default the tests refuse to run while another StageRack or another audio host is open: they would share the device and falsify the numbers.");
        busyToggle.setToggleState (cfg.getBool ("ignoreBusy", false), juce::dontSendNotification);
        busyToggle.onClick = [this] { cfg.set ("ignoreBusy", busyToggle.getToggleState()); };
        form.addWide (busyToggle);
        form.header ("REPORTS");
        autoSave.setButtonText ("Save a report after every test");
        autoSave.setToggleState (cfg.getBool ("autoSave", true), juce::dontSendNotification);
        autoSave.onClick = [this] { cfg.set ("autoSave", autoSave.getToggleState()); };
        form.addWide (autoSave);

        format.addItemList ({ "Text (.txt)", "JSON (.json)", "Both" }, 1);
        format.setSelectedId (cfg.getInt ("reportFormat", 0) + 1, juce::dontSendNotification);
        format.onChange = [this] { cfg.set ("reportFormat", format.getSelectedId() - 1); };
        form.addRow ("Report format", &format);

        folder.setText (cfg.reportsFolder().getFullPathName(), juce::dontSendNotification);
        folder.setFont (theme::font (11.5f));
        folder.setColour (juce::Label::textColourId, theme::textDim);
        form.addRow ("Reports folder", &folder).height = 22;

        choose.setButtonText ("Choose folder...");
        choose.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Folder for the reports", cfg.reportsFolder(), "*");
            chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      if (fc.getResult() != juce::File())
                                      {
                                          cfg.set ("reportsFolder", fc.getResult().getFullPathName());
                                          folder.setText (fc.getResult().getFullPathName(), juce::dontSendNotification);
                                      }
                                  });
        };
        reveal.setButtonText ("Show in Finder");
        reveal.onClick = [this] { cfg.reportsFolder().createDirectory(); cfg.reportsFolder().revealToUser(); };
        buttons.addAndMakeVisible (choose);
        buttons.addAndMakeVisible (reveal);
        buttons.onResize = [this] { auto r = buttons.getLocalBounds(); choose.setBounds (r.removeFromLeft (140)); r.removeFromLeft (8); reveal.setBounds (r.removeFromLeft (140)); };
        form.addWide (buttons);
    }

    struct Pair final : juce::Component
    {
        std::function<void()> onResize;
        void resized() override { if (onResize) onResize(); }
    };

    Cfg cfg;
    juce::ToggleButton autoSave, busyToggle;
    juce::ComboBox format;
    juce::Label folder;
    juce::TextButton choose, reveal;
    Pair buttons;
    std::unique_ptr<juce::FileChooser> chooser;
};

//==============================================================================
juce::ComboBox& fillCombo (juce::ComboBox& c, std::initializer_list<const char*> items, int selectedIndex)
{
    int id = 1;
    for (auto* s : items)
        c.addItem (s, id++);
    c.setSelectedItemIndex (selectedIndex, juce::dontSendNotification);
    return c;
}

juce::TextEditor& numberEditor (juce::TextEditor& e, const juce::String& text, const juce::String& allowed = "0123456789")
{
    e.setInputRestrictions (6, allowed);
    e.setText (text, juce::dontSendNotification);
    e.setFont (theme::font (13.0f));
    return e;
}

//==============================================================================
class PerformanceTab final : public juce::Component, private juce::Timer
{
public:
    PerformanceTab (AudioEngine& e, PluginManager& p, Reporter& rep)
        : engine (e), pm (p), cfg (p), reporter (rep), runner (e)
    {
        buildOptions();
        reportOpts = std::make_unique<ReportOptions> (p, form);
        addAndMakeVisible (view);
        view.setViewedComponent (&form, false);
        view.setScrollBarsShown (true, false);
        addAndMakeVisible (start);
        addAndMakeVisible (progressBar);
        addAndMakeVisible (statusLabel);
        addAndMakeVisible (result);
        addAndMakeVisible (copy);
        addAndMakeVisible (save);
        addAndMakeVisible (openReport);

        start.setButtonText ("Start test");
        start.onClick = [this] { runner.isRunning() ? runner.cancel() : startTest(); };
        statusLabel.setFont (theme::font (12.0f));
        statusLabel.setColour (juce::Label::textColourId, theme::textDim);
        copy.setButtonText ("Copy");
        copy.onClick = [this] { if (result.hasResult()) juce::SystemClipboard::copyTextToClipboard (perf::toText (result.get())); };
        save.setButtonText ("Save as...");
        save.onClick = [this] { saveAs(); };
        openReport.setButtonText ("Open report");
        openReport.onClick = [this] { if (reporter.lastReport.existsAsFile()) reporter.lastReport.startAsProcess(); };
        updateEnabled();

        runner.onFinished = [this] (const perf::Result& r, bool cancelled)
        {
            progressValue = 0;
            start.setButtonText ("Start test");
            statusLabel.setText (cancelled ? "Cancelled: the engine is back on the device." : "Done. The engine is back on the device.", juce::dontSendNotification);

            if (! cancelled)
            {
                result.setResult (r);
                reporter.store (perf::toVar (r), perf::toText (r), "StageRack-perf-" + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S"));
                openReport.setEnabled (reporter.lastReport.existsAsFile());
                if (onHistoryChanged) onHistoryChanged();
            }

            updateEnabled();
            resized();
        };
        runner.onProgress = [this] { progressValue = runner.getProgress(); statusLabel.setText (runner.getStatus(), juce::dontSendNotification); };

        // the last result of a run in this app, from the history
        auto h = perf::loadHistory (PluginManager::getDataDirectory());
        for (int i = h.size() - 1; i >= 0; --i)
            if (h[i].getProperty ("type", {}).toString() == "performance")
            {
                result.setResult (perf::fromVar (h[i]));
                break;
            }
    }

    ~PerformanceTab() override { runner.cancel(); }

    std::function<void()> onHistoryChanged;
    perf::PerfTestRunner& getRunner() { return runner; }
    PerfResultView& getResultView() { return result; }

    void setSource (int index) { sourceBox.setSelectedItemIndex (index, juce::sendNotification); }

    void paint (juce::Graphics& g) override { g.fillAll (theme::bg); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10);
        auto left = r.removeFromLeft (360);
        auto bottom = left.removeFromBottom (86);
        view.setBounds (left);
        form.layoutFor (juce::jmax (200, view.getMaximumVisibleWidth() - 2));

        start.setBounds (bottom.removeFromTop (30));
        bottom.removeFromTop (6);
        progressBar.setBounds (bottom.removeFromTop (14));
        bottom.removeFromTop (4);
        statusLabel.setBounds (bottom.removeFromTop (20));

        r.removeFromLeft (10);
        auto buttons = r.removeFromBottom (30);
        r.removeFromBottom (6);
        result.setBounds (r);
        copy.setBounds (buttons.removeFromLeft (90));
        buttons.removeFromLeft (8);
        save.setBounds (buttons.removeFromLeft (110));
        buttons.removeFromLeft (8);
        openReport.setBounds (buttons.removeFromLeft (120));
    }

private:
    void buildOptions()
    {
        form.header ("WHAT TO MEASURE");
        fillCombo (sourceBox, { "The open session", "N racks of one plugin" }, cfg.getInt ("source", 0));
        sourceBox.onChange = [this] { cfg.set ("source", sourceBox.getSelectedItemIndex()); syncVisibility(); };
        form.addRow ("Load", &sourceBox, "The open session: its racks and plugins run exactly as in the show, on the real device, with test noise at the inputs.\n"
                                         "N racks of one plugin: a benchmark in a separate process (the same as --bench-device) on any buffer size, without touching your session.");

        fillCombo (secondsBox, { "10 s", "30 s", "60 s", "120 s", "300 s" }, cfg.getInt ("secondsIdx", 1));
        secondsBox.onChange = [this] { cfg.set ("secondsIdx", secondsBox.getSelectedItemIndex()); };
        form.addRow ("Duration", &secondsBox, "How long the callbacks are timed (after the warm-up).");

        fillCombo (warmupBox, { "1 s", "2 s", "5 s", "10 s" }, cfg.getInt ("warmupIdx", 1));
        warmupBox.onChange = [this] { cfg.set ("warmupIdx", warmupBox.getSelectedItemIndex()); };
        form.addRow ("Warm-up", &warmupBox, "Callbacks before the measuring starts are not counted (cores waking up, plugins settling).");
        rowWarmup = (int) form.rows.size() - 1;

        fillCombo (inputsBox, { "Test noise (repeatable)", "The real inputs" }, cfg.getInt ("realInputs", 0));
        inputsBox.onChange = [this] { cfg.set ("realInputs", inputsBox.getSelectedItemIndex()); syncVisibility(); };
        form.addRow ("Input signal", &inputsBox, "Test noise: every input a rack reads gets the same seeded noise, so plugins that react to the signal (De-Feedback, EverClean) really work and runs can be compared.\n"
                                                 "Real inputs: what the interface sends now (silent if nothing is connected: the plugins then idle and the result is optimistic).");
        rowInputs = (int) form.rows.size() - 1;

        numberEditor (seedEdit, juce::String (cfg.getInt ("seed", 1)));
        seedEdit.onTextChange = [this] { cfg.set ("seed", seedEdit.getText().getIntValue()); };
        form.addRow ("Noise seed", &seedEdit, "The same seed gives the same noise: comparable runs.");
        rowSeed = (int) form.rows.size() - 1;

        fillCombo (levelBox, { "-40 dBFS", "-30 dBFS", "-20 dBFS", "-12 dBFS", "-6 dBFS" }, cfg.getInt ("noiseIdx", 2));
        levelBox.onChange = [this] { cfg.set ("noiseIdx", levelBox.getSelectedItemIndex()); };
        form.addRow ("Noise level", &levelBox);
        rowLevel = (int) form.rows.size() - 1;

        // synthetic
        form.header ("TEST RACKS");
        rowSynthHeader = (int) form.rows.size() - 1;

        plugins = collectPlugins();
        for (int i = 0; i < plugins.size(); ++i)
            pluginBox.addItem (plugins[i].name + "  (" + plugins[i].pluginFormatName + ")", i + 1);
        pluginBox.setTextWhenNothingSelected ("No plugin found");
        pluginBox.setSelectedItemIndex (juce::jlimit (0, juce::jmax (0, plugins.size() - 1), defaultPluginIndex()), juce::dontSendNotification);
        pluginBox.onChange = [this] { cfg.set ("pluginId", plugins[pluginBox.getSelectedItemIndex()].fileOrIdentifier); };
        form.addRow ("Plugin", &pluginBox, "Default: Alpha Labs De-Feedback (AU) when it is installed.");

        numberEditor (racksEdit, juce::String (cfg.getInt ("racks", 8)));
        racksEdit.onTextChange = [this] { cfg.set ("racks", juce::jlimit (1, 128, racksEdit.getText().getIntValue())); };
        form.addRow ("Racks", &racksEdit, "How many racks, each with the plugin (1-128).");

        numberEditor (perRackEdit, juce::String (cfg.getInt ("perRack", 1)));
        perRackEdit.onTextChange = [this] { cfg.set ("perRack", juce::jlimit (1, 8, perRackEdit.getText().getIntValue())); };
        form.addRow ("Plugins per rack", &perRackEdit, "Instances in series in each rack (1-8).");

        fillCombo (bufferBox, { "16", "32", "64", "128", "256", "512" }, cfg.getInt ("bufferIdx", 1));
        bufferBox.onChange = [this] { cfg.set ("bufferIdx", bufferBox.getSelectedItemIndex()); };
        form.addRow ("Buffer (samples)", &bufferBox, "The test racks run on their own, with this buffer: your session's buffer is not changed.");

        deviceBox.addItem ("The current device", 1);
        for (auto* type : engine.getDeviceManager().getAvailableDeviceTypes())
            for (auto& n : type->getDeviceNames (false))
                if (! devices.contains (n))
                {
                    devices.add (n);
                    deviceBox.addItem (n, devices.size() + 1);
                }
        const auto savedDevice = cfg.getString ("deviceName");
        deviceBox.setSelectedId (savedDevice.isEmpty() || ! devices.contains (savedDevice) ? 1 : devices.indexOf (savedDevice) + 2, juce::dontSendNotification);
        deviceBox.onChange = [this] { cfg.set ("deviceName", deviceBox.getSelectedId() <= 1 ? juce::String() : devices[deviceBox.getSelectedId() - 2]); };
        form.addRow ("Device", &deviceBox, "The interface the test racks run on (48 kHz). Your session releases it while the test runs.");

        fillCombo (workersBox, { "Automatic (P-cores - 1)", "0 workers (one thread)", "1 worker", "2 workers", "3 workers", "4 workers", "5 workers", "6 workers", "7 workers" },
                   cfg.getInt ("workersIdx", 0));
        workersBox.onChange = [this] { cfg.set ("workersIdx", workersBox.getSelectedItemIndex()); };
        form.addRow ("Worker threads", &workersBox);
        rowSynthEnd = (int) form.rows.size() - 1;

        form.header ("VERDICT THRESHOLDS");
        numberEditor (worstEdit, juce::String (cfg.getDouble ("worstWarn", 70.0), 0));
        worstEdit.onTextChange = [this] { cfg.set ("worstWarn", juce::jlimit (10.0, 99.0, worstEdit.getText().getDoubleValue())); };
        form.addRow ("Worst callback at most", &worstEdit, "AT THE LIMIT when the worst callback uses more than this % of the buffer time.");
        form.rows.back()->controlWidth = 70;

        numberEditor (p99Edit, juce::String (cfg.getDouble ("p99Warn", 50.0), 0));
        p99Edit.onTextChange = [this] { cfg.set ("p99Warn", juce::jlimit (10.0, 99.0, p99Edit.getText().getDoubleValue())); };
        form.addRow ("99th percentile at most", &p99Edit, "AT THE LIMIT when 1 callback in 100 uses more than this % of the buffer time.");
        form.rows.back()->controlWidth = 70;

        numberEditor (lateEdit, juce::String (cfg.getInt ("lateTolerated", 0)));
        lateEdit.onTextChange = [this] { cfg.set ("lateTolerated", juce::jmax (0, lateEdit.getText().getIntValue())); };
        form.addRow ("Late callbacks allowed", &lateEdit, "NOT ENOUGH when more callbacks than this exceed the buffer time.");
        form.rows.back()->controlWidth = 70;

        syncVisibility();
    }

    static juce::Array<juce::PluginDescription> collectPlugins_ (PluginManager& pm)
    {
        juce::Array<juce::PluginDescription> out;
        for (auto& d : pm.getKnownList().getTypes())
            if (! d.isInstrument)
                out.add (d);

        std::sort (out.begin(), out.end(), [] (const juce::PluginDescription& a, const juce::PluginDescription& b) { return a.name.compareIgnoreCase (b.name) < 0; });
        return out;
    }

    juce::Array<juce::PluginDescription> collectPlugins() { return collectPlugins_ (pm); }

    int defaultPluginIndex() const
    {
        const auto saved = cfg.getString ("pluginId");

        for (int i = 0; i < plugins.size(); ++i)
            if (saved.isNotEmpty() && plugins[i].fileOrIdentifier == saved)
                return i;

        for (int i = 0; i < plugins.size(); ++i)
            if (plugins[i].name.containsIgnoreCase ("defeedback") || plugins[i].name.containsIgnoreCase ("de-feedback"))
                if (plugins[i].pluginFormatName == "AudioUnit")
                    return i;

        for (int i = 0; i < plugins.size(); ++i)
            if (plugins[i].name.containsIgnoreCase ("defeedback") || plugins[i].name.containsIgnoreCase ("de-feedback"))
                return i;

        return 0;
    }

    void syncVisibility()
    {
        const bool synth = sourceBox.getSelectedItemIndex() == 1;
        const bool noise = inputsBox.getSelectedItemIndex() == 0;
        form.showRow (*form.rows[(size_t) rowWarmup], ! synth);
        form.showRow (*form.rows[(size_t) rowInputs], ! synth);
        form.showRow (*form.rows[(size_t) rowSeed], ! synth && noise);
        form.showRow (*form.rows[(size_t) rowLevel], ! synth && noise);

        for (int i = rowSynthHeader; i <= rowSynthEnd; ++i)
            form.showRow (*form.rows[(size_t) i], synth);

        resized();
    }

    void updateEnabled()
    {
        const bool running = runner.isRunning();
        form.setEnabled (! running);
        start.setButtonText (running ? "Cancel" : "Start test");
        copy.setEnabled (result.hasResult());
        save.setEnabled (result.hasResult());
        openReport.setEnabled (reporter.lastReport.existsAsFile());

        if (running)
            startTimerHz (10);
        else
            stopTimer();
    }

    void timerCallback() override { progressBar.repaint(); }

    void startTest()
    {
        perf::PerfOptions o;
        static const int seconds[] = { 10, 30, 60, 120, 300 };
        static const double warm[] = { 1, 2, 5, 10 };
        static const double levels[] = { -40, -30, -20, -12, -6 };
        o.ignoreBusy = cfg.getBool ("ignoreBusy", false);
        o.source = sourceBox.getSelectedItemIndex() == 1 ? perf::PerfOptions::synthetic : perf::PerfOptions::currentSession;
        o.seconds = seconds[juce::jlimit (0, 4, secondsBox.getSelectedItemIndex())];
        o.warmupSec = warm[juce::jlimit (0, 3, warmupBox.getSelectedItemIndex())];
        o.realInputs = inputsBox.getSelectedItemIndex() == 1;
        o.seed = seedEdit.getText().getIntValue();
        o.noiseDb = levels[juce::jlimit (0, 4, levelBox.getSelectedItemIndex())];
        o.thresholds.worstWarnPct = juce::jlimit (10.0, 99.0, worstEdit.getText().getDoubleValue());
        o.thresholds.p99WarnPct = juce::jlimit (10.0, 99.0, p99Edit.getText().getDoubleValue());
        o.thresholds.lateTolerated = juce::jmax (0, lateEdit.getText().getIntValue());

        if (o.source == perf::PerfOptions::synthetic)
        {
            const auto idx = pluginBox.getSelectedItemIndex();
            if (idx >= 0 && idx < plugins.size())
            {
                o.format = plugins[idx].pluginFormatName;
                o.pluginId = plugins[idx].fileOrIdentifier;
                o.pluginName = plugins[idx].name;
            }
            o.racks = juce::jlimit (1, 128, racksEdit.getText().getIntValue());
            o.perRack = juce::jlimit (1, 8, perRackEdit.getText().getIntValue());
            o.buffer = juce::String (bufferBox.getText()).getIntValue();
            o.deviceHint = deviceBox.getSelectedId() <= 1 ? juce::String() : devices[deviceBox.getSelectedId() - 2];
            o.workers = workersBox.getSelectedItemIndex() == 0 ? -1 : workersBox.getSelectedItemIndex() - 1;
        }

        juce::String err;

        if (! runner.start (o, err))
        {
            statusLabel.setText (err, juce::dontSendNotification);
            statusLabel.setColour (juce::Label::textColourId, theme::amber);
            return;
        }

        statusLabel.setColour (juce::Label::textColourId, theme::textDim);
        updateEnabled();
    }

    void saveAs()
    {
        chooser = std::make_unique<juce::FileChooser> ("Save the result", cfg.reportsFolder().getChildFile ("StageRack-perf.txt"), "*.txt;*.json");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
                              {
                                  auto f = fc.getResult();
                                  if (f == juce::File() || ! result.hasResult())
                                      return;
                                  f.replaceWithText (f.hasFileExtension ("json") ? juce::JSON::toString (perf::toVar (result.get())) : perf::toText (result.get()));
                              });
    }

    struct Bar final : juce::Component
    {
        explicit Bar (const double& v) : value (v) {}
        void paint (juce::Graphics& g) override
        {
            g.setColour (theme::well);
            g.fillRoundedRectangle (getLocalBounds().toFloat(), 4.0f);
            g.setColour (theme::accent);
            g.fillRoundedRectangle (getLocalBounds().toFloat().withWidth ((float) getWidth() * (float) juce::jlimit (0.0, 1.0, value)), 4.0f);
        }
        const double& value;
    };

    AudioEngine& engine;
    PluginManager& pm;
    Cfg cfg;
    Reporter& reporter;
    perf::PerfTestRunner runner;
    Form form;
    std::unique_ptr<ReportOptions> reportOpts;
    juce::Viewport view;
    juce::TextButton start, copy, save, openReport;
    double progressValue = 0;
    Bar progressBar { progressValue };
    juce::Label statusLabel;
    PerfResultView result;
    juce::ComboBox sourceBox, secondsBox, warmupBox, inputsBox, levelBox, pluginBox, bufferBox, deviceBox, workersBox;
    juce::TextEditor seedEdit, racksEdit, perRackEdit, worstEdit, p99Edit, lateEdit;
    juce::Array<juce::PluginDescription> plugins;
    juce::StringArray devices;
    int rowWarmup = 0, rowInputs = 0, rowSeed = 0, rowLevel = 0, rowSynthHeader = 0, rowSynthEnd = 0;
    std::unique_ptr<juce::FileChooser> chooser;
};

//==============================================================================
class LatencyTab final : public juce::Component
{
public:
    LatencyTab (AudioEngine& e, PluginManager& p, Reporter& rep)
        : engine (e), cfg (p), reporter (rep), runner (e)
    {
        form.header ("SIGNAL");
        fillCombo (signalBox, { "Noise burst (seeded)", "Log sweep", "Click" }, cfg.getInt ("latSignal", 0));
        signalBox.onChange = [this] { cfg.set ("latSignal", signalBox.getSelectedItemIndex()); };
        form.addRow ("Test signal", &signalBox, "Noise burst: the most precise. Log sweep: for gear that mutes noise. Click: a single sample (needs a clean path).");

        fillCombo (repsBox, { "4", "8", "16", "32" }, cfg.getInt ("latRepsIdx", 1));
        repsBox.onChange = [this] { cfg.set ("latRepsIdx", repsBox.getSelectedItemIndex()); };
        form.addRow ("Repetitions", &repsBox, "The median is reported; min and max show the jitter.");

        fillCombo (levelBox, { "-30 dBFS", "-20 dBFS", "-12 dBFS", "-6 dBFS" }, cfg.getInt ("latLevelIdx", 1));
        levelBox.onChange = [this] { cfg.set ("latLevelIdx", levelBox.getSelectedItemIndex()); };
        form.addRow ("Level", &levelBox, "Level of the signal played on the output of the loopback.");

        numberEditor (seedEdit, juce::String (cfg.getInt ("latSeed", 1)));
        seedEdit.onTextChange = [this] { cfg.set ("latSeed", seedEdit.getText().getIntValue()); };
        form.addRow ("Noise seed", &seedEdit);

        fillCombo (rangeBox, { "100 ms", "200 ms", "500 ms", "1000 ms" }, cfg.getInt ("latRangeIdx", 1));
        rangeBox.onChange = [this] { cfg.set ("latRangeIdx", rangeBox.getSelectedItemIndex()); };
        form.addRow ("Search up to", &rangeBox, "The longest latency looked for. Dante and big buffers can take a few hundred ms.");

        form.header ("DEVICE LOOPBACK  (needs a cable)");
        loopToggle.setButtonText (juce::String::fromUTF8 ("Measure out \xe2\x86\x92 cable \xe2\x86\x92 in"));
        loopToggle.setToggleState (cfg.getBool ("latLoop", true), juce::dontSendNotification);
        loopToggle.onClick = [this] { cfg.set ("latLoop", loopToggle.getToggleState()); };
        form.addWide (loopToggle);
        form.addRow ("Play on output", &outBox, "Only this output carries the signal; every other one is silent. Make sure it is not connected to the PA.");
        form.addRow ("Record on input", &inBox, "The input the cable (or the interface's loopback) comes back on.");
        outBox.onChange = [this] { cfg.set ("latOut", outBox.getSelectedItemIndex()); };
        inBox.onChange = [this] { cfg.set ("latIn", inBox.getSelectedItemIndex()); };
        refresh.setButtonText ("Reload channels");
        refresh.onClick = [this] { fillChannels(); };
        form.addWide (refresh);

        form.header ("INSIDE THE ENGINE  (no cable)");
        rackToggle.setButtonText (juce::String::fromUTF8 ("Measure one rack's input \xe2\x86\x92 output"));
        rackToggle.setToggleState (cfg.getBool ("latRack", false), juce::dontSendNotification);
        rackToggle.onClick = [this] { cfg.set ("latRack", rackToggle.getToggleState()); };
        form.addWide (rackToggle);
        form.addRow ("Rack", &rackBox, "The signal is sent into the rack's input channel and found at its output: the latency of its plugins plus the compensation. Nothing is sent to the device.");
        rackBox.onChange = [this] { cfg.set ("latRackName", rackBox.getText()); };

        reportOpts = std::make_unique<ReportOptions> (p, form);
        fillChannels();
        fillRacks();

        addAndMakeVisible (view);
        view.setViewedComponent (&form, false);
        view.setScrollBarsShown (true, false);
        addAndMakeVisible (start);
        addAndMakeVisible (progressBar);
        addAndMakeVisible (statusLabel);
        addAndMakeVisible (result);
        addAndMakeVisible (copy);
        addAndMakeVisible (openReport);
        start.setButtonText ("Start test");
        start.onClick = [this] { runner.isRunning() ? runner.cancel() : confirmAndStart(); };
        statusLabel.setFont (theme::font (12.0f));
        statusLabel.setColour (juce::Label::textColourId, theme::textDim);
        copy.setButtonText ("Copy");
        copy.onClick = [this] { if (result.hasResult()) juce::SystemClipboard::copyTextToClipboard (perf::toText (result.get())); };
        openReport.setButtonText ("Open report");
        openReport.onClick = [this] { if (reporter.lastReport.existsAsFile()) reporter.lastReport.startAsProcess(); };
        copy.setEnabled (false);
        openReport.setEnabled (false);

        runner.onProgress = [this] { progressValue = runner.getProgress(); statusLabel.setText (runner.getStatus(), juce::dontSendNotification); };
        runner.onFinished = [this] (const perf::LatencyResult& r, bool cancelled)
        {
            progressValue = 0;
            start.setButtonText ("Start test");
            form.setEnabled (true);
            statusLabel.setText (cancelled ? "Cancelled: the engine is back on the device." : "Done. The engine is back on the device.", juce::dontSendNotification);

            if (! cancelled)
            {
                result.setResult (r);
                reporter.store (perf::toVar (r), perf::toText (r), "StageRack-latency-" + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S"));
                copy.setEnabled (true);
                openReport.setEnabled (reporter.lastReport.existsAsFile());
                if (onHistoryChanged) onHistoryChanged();
            }

            resized();
        };

        auto h = perf::loadHistory (PluginManager::getDataDirectory());
        for (int i = h.size() - 1; i >= 0; --i)
            if (h[i].getProperty ("type", {}).toString() == "latency")
            {
                result.setResult (perf::latencyFromVar (h[i]));
                copy.setEnabled (true);
                break;
            }
    }

    ~LatencyTab() override { runner.cancel(); }

    std::function<void()> onHistoryChanged;
    LatencyResultView& getResultView() { return result; }

    void paint (juce::Graphics& g) override { g.fillAll (theme::bg); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10);
        auto left = r.removeFromLeft (360);
        auto bottom = left.removeFromBottom (86);
        view.setBounds (left);
        form.layoutFor (juce::jmax (200, view.getMaximumVisibleWidth() - 2));
        start.setBounds (bottom.removeFromTop (30));
        bottom.removeFromTop (6);
        progressBar.setBounds (bottom.removeFromTop (14));
        bottom.removeFromTop (4);
        statusLabel.setBounds (bottom.removeFromTop (20));

        r.removeFromLeft (10);
        auto buttons = r.removeFromBottom (30);
        r.removeFromBottom (6);
        result.setBounds (r);
        copy.setBounds (buttons.removeFromLeft (90));
        buttons.removeFromLeft (8);
        openReport.setBounds (buttons.removeFromLeft (120));
    }

    void visibilityChanged() override { if (isVisible() && ! runner.isRunning()) { fillChannels(); fillRacks(); } }

private:
    void fillChannels()
    {
        const auto ch = engine.getDeviceChannels();
        const auto oldOut = cfg.getInt ("latOut", 0), oldIn = cfg.getInt ("latIn", 0);
        outBox.clear (juce::dontSendNotification);
        inBox.clear (juce::dontSendNotification);
        outIdx.clear();
        inIdx.clear();

        for (int i = 0; i < ch.outs.size(); ++i)
            if (ch.activeOuts[i])
            {
                outIdx.add (i);
                outBox.addItem (juce::String (i + 1) + "  " + ch.outs[i], outIdx.size());
            }

        for (int i = 0; i < ch.ins.size(); ++i)
            if (ch.activeIns[i])
            {
                inIdx.add (i);
                inBox.addItem (juce::String (i + 1) + "  " + ch.ins[i], inIdx.size());
            }

        outBox.setSelectedItemIndex (juce::jlimit (0, juce::jmax (0, outIdx.size() - 1), oldOut), juce::dontSendNotification);
        inBox.setSelectedItemIndex (juce::jlimit (0, juce::jmax (0, inIdx.size() - 1), oldIn), juce::dontSendNotification);
        outBox.setTextWhenNothingSelected ("No active output");
        inBox.setTextWhenNothingSelected ("No active input");
    }

    void fillRacks()
    {
        const auto wanted = cfg.getString ("latRackName");
        rackBox.clear (juce::dontSendNotification);
        rackIds.clear();

        for (int i = 0; i < engine.getNumRacks(); ++i)
        {
            auto& rk = engine.getRack (i);
            rackIds.add (rk.getId());
            rackBox.addItem (rk.name, rackIds.size());
            if (rk.name == wanted)
                rackBox.setSelectedItemIndex (rackIds.size() - 1, juce::dontSendNotification);
        }

        if (rackBox.getSelectedItemIndex() < 0 && rackIds.size() > 0)
            rackBox.setSelectedItemIndex (0, juce::dontSendNotification);

        rackBox.setTextWhenNothingSelected ("No racks");
    }

    void confirmAndStart()
    {
        if (! loopToggle.getToggleState() && ! rackToggle.getToggleState())
        {
            statusLabel.setText ("Turn on the loopback, the rack, or both.", juce::dontSendNotification);
            return;
        }

        if (! loopToggle.getToggleState())
        {
            begin();
            return;
        }

        const auto outName = outBox.getText();
        juce::Component::SafePointer<LatencyTab> safe (this);
        juce::AlertWindow::showAsync (juce::MessageBoxOptions().withIconType (juce::MessageBoxIconType::WarningIcon)
                                          .withTitle ("Play the test signal")
                                          .withMessage ("The test plays a signal (" + levelBox.getText() + ") on output \"" + outName + "\" for a few seconds, and nothing on the other outputs.\n\n"
                                                        "Make sure that output is not connected to the PA or to monitors, only to the cable that goes back to the input.")
                                          .withButton ("Play it", 1).withButton ("Cancel", 0),
                                      juce::ModalCallbackFunction::create ([safe] (int r) { if (safe != nullptr && r == 1) safe->begin(); }));
    }

    void begin()
    {
        perf::LatencyOptions o;
        static const int reps[] = { 4, 8, 16, 32 };
        static const double levels[] = { -30, -20, -12, -6 };
        static const int ranges[] = { 100, 200, 500, 1000 };
        o.ignoreBusy = cfg.getBool ("ignoreBusy", false);
        o.signal = (perf::Signal) signalBox.getSelectedItemIndex();
        o.reps = reps[juce::jlimit (0, 3, repsBox.getSelectedItemIndex())];
        o.levelDb = levels[juce::jlimit (0, 3, levelBox.getSelectedItemIndex())];
        o.seed = seedEdit.getText().getIntValue();
        o.maxLatencyMs = ranges[juce::jlimit (0, 3, rangeBox.getSelectedItemIndex())];
        o.doLoop = loopToggle.getToggleState();
        o.loopOut = outIdx.size() > 0 ? outIdx[juce::jlimit (0, outIdx.size() - 1, outBox.getSelectedItemIndex())] : 0;
        o.loopIn = inIdx.size() > 0 ? inIdx[juce::jlimit (0, inIdx.size() - 1, inBox.getSelectedItemIndex())] : 0;
        o.doRack = rackToggle.getToggleState();
        o.rackId = rackIds.size() > 0 ? rackIds[juce::jlimit (0, rackIds.size() - 1, rackBox.getSelectedItemIndex())] : -1;
        juce::String err;

        if (! runner.start (o, err))
        {
            statusLabel.setText (err, juce::dontSendNotification);
            statusLabel.setColour (juce::Label::textColourId, theme::amber);
            return;
        }

        statusLabel.setColour (juce::Label::textColourId, theme::textDim);
        start.setButtonText ("Cancel");
        form.setEnabled (false);
    }

    struct Bar final : juce::Component
    {
        explicit Bar (const double& v) : value (v) {}
        void paint (juce::Graphics& g) override
        {
            g.setColour (theme::well);
            g.fillRoundedRectangle (getLocalBounds().toFloat(), 4.0f);
            g.setColour (theme::accent);
            g.fillRoundedRectangle (getLocalBounds().toFloat().withWidth ((float) getWidth() * (float) juce::jlimit (0.0, 1.0, value)), 4.0f);
        }
        const double& value;
    };

    AudioEngine& engine;
    Cfg cfg;
    Reporter& reporter;
    perf::LatencyRunner runner;
    Form form;
    std::unique_ptr<ReportOptions> reportOpts;
    juce::Viewport view;
    juce::TextButton start, copy, openReport, refresh;
    double progressValue = 0;
    Bar progressBar { progressValue };
    juce::Label statusLabel;
    LatencyResultView result;
    juce::ComboBox signalBox, repsBox, levelBox, rangeBox, outBox, inBox, rackBox;
    juce::TextEditor seedEdit;
    juce::ToggleButton loopToggle, rackToggle;
    juce::Array<int> outIdx, inIdx, rackIds;
};

//==============================================================================
class HistoryTab final : public juce::Component, private juce::ListBoxModel
{
public:
    HistoryTab (PluginManager& p) : cfg (p)
    {
        addAndMakeVisible (list);
        list.setModel (this);
        list.setRowHeight (24);
        list.setColour (juce::ListBox::backgroundColourId, theme::panel);
        addAndMakeVisible (details);
        details.setMultiLine (true, true);
        details.setReadOnly (true);
        details.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::plain));
        details.setColour (juce::TextEditor::backgroundColourId, theme::panel);
        details.setColour (juce::TextEditor::textColourId, theme::text);
        details.setColour (juce::TextEditor::outlineColourId, theme::outline);
        for (auto* b : { &remove, &clear, &exportAll, &copy })
            addAndMakeVisible (*b);
        remove.setButtonText ("Delete");
        clear.setButtonText ("Clear all");
        exportAll.setButtonText ("Export all (JSON)...");
        copy.setButtonText ("Copy");
        remove.onClick = [this] { deleteSelected(); };
        clear.onClick = [this] { entries.clear(); persist(); reload(); };
        copy.onClick = [this] { juce::SystemClipboard::copyTextToClipboard (details.getText()); };
        exportAll.onClick = [this]
        {
            chooser = std::make_unique<juce::FileChooser> ("Export the history", cfg.reportsFolder().getChildFile ("StageRack-history.json"), "*.json");
            chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                                  [this] (const juce::FileChooser& fc)
                                  {
                                      if (fc.getResult() != juce::File())
                                          fc.getResult().replaceWithText (juce::JSON::toString (juce::var (entries)));
                                  });
        };
        reload();
    }

    void reload()
    {
        entries = perf::loadHistory (PluginManager::getDataDirectory());
        list.updateContent();
        if (entries.size() > 0)
            list.selectRow (0);
        else
            details.setText ("No measurements yet. Run a performance or latency test: every result is kept here.", false);
        list.repaint();
    }

    void paint (juce::Graphics& g) override { g.fillAll (theme::bg); }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10);
        auto bottom = r.removeFromBottom (30);
        r.removeFromBottom (6);
        list.setBounds (r.removeFromLeft (r.getWidth() * 5 / 11));
        r.removeFromLeft (8);
        details.setBounds (r);
        remove.setBounds (bottom.removeFromLeft (90));
        bottom.removeFromLeft (8);
        clear.setBounds (bottom.removeFromLeft (90));
        bottom.removeFromLeft (8);
        exportAll.setBounds (bottom.removeFromLeft (170));
        bottom.removeFromLeft (8);
        copy.setBounds (bottom.removeFromLeft (80));
    }

    void visibilityChanged() override { if (isVisible()) reload(); }

private:
    int getNumRows() override { return entries.size(); }

    const juce::var& at (int row) const { return entries.getReference (entries.size() - 1 - row); }   // newest first

    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (row >= entries.size())
            return;

        if (selected)
        {
            g.setColour (theme::panelLight);
            g.fillRect (0, 0, w, h);
        }

        const auto& v = at (row);
        juce::Colour c = theme::text;

        if (v.getProperty ("type", {}).toString() == "performance")
            c = verdictColour (perf::fromVar (v).verdict);
        else
            c = theme::accent;

        g.setColour (c);
        g.fillRect (0, 3, 3, h - 6);
        g.setColour (theme::text);
        g.setFont (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
        g.drawText (historyLine (v), 10, 0, w - 12, h, juce::Justification::centredLeft, true);
    }

    void selectedRowsChanged (int row) override
    {
        if (row < 0 || row >= entries.size())
            return;

        const auto& v = at (row);
        details.setText (v.getProperty ("type", {}).toString() == "latency" ? perf::toText (perf::latencyFromVar (v)) : perf::toText (perf::fromVar (v)), false);
    }

    void deleteSelected()
    {
        const auto row = list.getSelectedRow();
        if (row < 0 || row >= entries.size())
            return;

        entries.remove (entries.size() - 1 - row);
        persist();
        reload();
    }

    void persist() { perf::saveHistory (PluginManager::getDataDirectory(), entries); }

    Cfg cfg;
    juce::ListBox list;
    juce::TextEditor details;
    juce::TextButton remove, clear, exportAll, copy;
    juce::Array<juce::var> entries;
    std::unique_ptr<juce::FileChooser> chooser;
};

//==============================================================================
class Content final : public juce::Component
{
public:
    Content (AudioEngine& e, PluginManager& p)
        : reporter (p), perfTab (e, p, reporter), latTab (e, p, reporter), histTab (p), tabs (juce::TabbedButtonBar::TabsAtTop)
    {
        tabs.setTabBarDepth (34);
        tabs.addTab ("Performance", theme::bg, &perfTab, false);
        tabs.addTab ("Latency", theme::bg, &latTab, false);
        tabs.addTab ("History", theme::bg, &histTab, false);
        tabs.setOutline (0);
        addAndMakeVisible (tabs);
        perfTab.onHistoryChanged = latTab.onHistoryChanged = [this] { histTab.reload(); };
        setSize (940, 700);
    }

    void resized() override { tabs.setBounds (getLocalBounds()); }
    void paint (juce::Graphics& g) override { g.fillAll (theme::bg); }

    void select (int i) { tabs.setCurrentTabIndex (i); }

    Reporter reporter;
    PerformanceTab perfTab;
    LatencyTab latTab;
    HistoryTab histTab;
    juce::TabbedComponent tabs;
};

class PerfWindow final : public juce::DocumentWindow
{
public:
    PerfWindow (AudioEngine& e, PluginManager& p)
        : juce::DocumentWindow ("Performance & latency test", theme::bg, juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton)
    {
        setUsingNativeTitleBar (true);
        setContentOwned (content = new Content (e, p), true);
        setResizable (true, false);
        setResizeLimits (820, 560, 1600, 1100);
        centreWithSize (getWidth(), getHeight());
    }

    void closeButtonPressed() override { setVisible (false); }   // a running test goes on; the window can come back
    Content* content = nullptr;
};

std::unique_ptr<PerfWindow> window;

} // namespace

//==============================================================================
void showPerformanceTestWindow (AudioEngine& e, PluginManager& p, int tab)
{
    if (window == nullptr)
        window = std::make_unique<PerfWindow> (e, p);

    window->content->select (tab);
    window->setVisible (true);
    window->toFront (true);
}

void renderPerformanceTestWindow (AudioEngine& e, PluginManager& p, const juce::File& dir)
{
    // a made-up result of each kind, to see the window without a device
    perf::Result r;
    r.whenMs = juce::Time::currentTimeMillis();
    r.source = "Current session"; r.device = "Dante Virtual Soundcard"; r.sampleRate = 48000; r.bufferSamples = 32; r.budgetMs = 32 / 48.0;
    r.seconds = 30; r.racks = 12; r.workers = 7; r.workgroup = true; r.callbacks = 44990; r.avgMs = 0.23; r.p50Ms = 0.22; r.p99Ms = 0.41; r.worstMs = 0.58; r.late = 3;
    r.engineLate = 3; r.skipped = 0;
    r.hist.assign ((size_t) perf::histBins, 0);
    for (int i = 0; i < perf::histBins; ++i)
        r.hist[(size_t) i] = (int) (40000.0 * std::exp (-std::pow ((i - 9.0) / 3.0, 2.0))) + (i == 22 ? 3 : 0);
    r.threads = { { "AudioIO", 97, 61.0 }, { "StageRack worker 1", 97, 43.0 }, { "StageRack worker 2", 97, 31.0 }, { "StageRack worker 3", 97, 12.0 }, { "main", 31, 4.0 } };
    r.topRacks = { { "Lead vocal", 0.21 } };
    perf::judge (r, {});

    perf::LatencyResult l;
    l.whenMs = r.whenMs; l.device = r.device; l.signal = "noise burst"; l.sampleRate = 48000; l.bufferSamples = 32; l.reps = 8;
    l.deviceInLatency = 61; l.deviceOutLatency = 58; l.loopMeasured = true; l.loopMedian = 187; l.loopMin = 187; l.loopMax = 188; l.loopConfidence = 96;
    l.loopOut = "Out 15"; l.loopIn = "In 15"; l.rackMeasured = true; l.rackName = "Lead vocal"; l.rackMedian = 0; l.rackMin = 0; l.rackMax = 0;
    l.rackPluginLatency = 0; l.rackReportedTotal = 0;

    auto h = perf::loadHistory (PluginManager::getDataDirectory());
    if (h.isEmpty())
    {
        h.add (perf::toVar (r));
        h.add (perf::toVar (l));
        perf::saveHistory (PluginManager::getDataDirectory(), h);
    }

    auto* w = new PerfWindow (e, p);   // leaked on purpose (the caller leaves with _Exit)
    w->content->perfTab.getResultView().setResult (r);
    w->content->latTab.getResultView().setResult (l);

    for (int tab = 0; tab < 3; ++tab)
    {
        w->content->select (tab);
        auto* c = w->content;
        juce::Image img (juce::Image::ARGB, c->getWidth(), c->getHeight(), true);
        juce::Graphics g (img);
        c->paintEntireComponent (g, true);
        juce::PNGImageFormat png;
        juce::FileOutputStream os (dir.getChildFile ("perftest-" + juce::String (tab) + ".png"));
        os.setPosition (0); os.truncate();
        png.writeImageToStream (img, os);
    }
}

} // namespace stagerack
