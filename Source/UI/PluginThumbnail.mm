#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#include <dlfcn.h>
#include "PluginThumbnail.h"
#include "../Plugins/Sandbox/SandboxedPlugin.h"

namespace stagerack
{

static constexpr int thumbnailMaxWidth = 520;

/** Renders the part of the window covered by `comp` (native subviews included) into an image. */
static juce::Image renderNative (juce::Component& comp)
{
    auto* peer = comp.getPeer();

    if (peer == nullptr || comp.getWidth() <= 0 || comp.getHeight() <= 0)
        return {};

    auto* root = (NSView*) peer->getNativeHandle();
    const auto area = peer->getComponent().getLocalArea (&comp, comp.getLocalBounds());

    // JUCE's NSView is flipped, so JUCE and AppKit coordinates match here
    const NSRect rect = NSMakeRect (area.getX(), area.getY(), area.getWidth(), area.getHeight());
    NSBitmapImageRep* rep = [root bitmapImageRepForCachingDisplayInRect: rect];

    if (rep == nil)
        return {};

    [root cacheDisplayInRect: rect toBitmapImageRep: rep];

    CGImageRef cg = rep.CGImage;

    if (cg == nullptr)
        return {};

    const auto srcW = (int) CGImageGetWidth (cg), srcH = (int) CGImageGetHeight (cg);
    const auto outW = juce::jmin (srcW, thumbnailMaxWidth);
    const auto outH = juce::jmax (1, srcH * outW / juce::jmax (1, srcW));

    juce::Image img (juce::Image::ARGB, outW, outH, true);
    {
        juce::Image::BitmapData bd (img, juce::Image::BitmapData::writeOnly);
        auto cs = CGColorSpaceCreateDeviceRGB();
        auto ctx = CGBitmapContextCreate (bd.data, (size_t) outW, (size_t) outH, 8, (size_t) bd.lineStride, cs,
                                          (uint32_t) kCGImageAlphaPremultipliedFirst | (uint32_t) kCGBitmapByteOrder32Little);
        CGColorSpaceRelease (cs);

        if (ctx == nullptr)
            return {};

        CGContextSetInterpolationQuality (ctx, kCGInterpolationHigh);
        CGContextDrawImage (ctx, CGRectMake (0, 0, outW, outH), cg);
        CGContextRelease (ctx);
    }

    return img;
}

/** The window server's picture of the window, cropped to `comp`: also sees editors that draw with
    Metal/OpenGL (FabFilter, Arturia, soothe...), which cacheDisplayInRect leaves blank. Our own windows
    need no screen-recording permission. The window must be opaque (alpha 0 = nothing composited). */
static juce::Image renderFromWindowServer (juce::Component& comp)
{
    auto* peer = comp.getPeer();
    if (peer == nullptr || comp.getWidth() <= 0 || comp.getHeight() <= 0)
        return {};

    auto* root = (NSView*) peer->getNativeHandle();
    NSWindow* window = root.window;

    using Fn = CGImageRef (*) (CGRect, uint32_t, uint32_t, uint32_t);
    static auto fn = (Fn) dlsym (RTLD_DEFAULT, "CGWindowListCreateImage");   // obsolete in the SDK, still there
    if (fn == nullptr || window == nil)
        return {};

    CGImageRef cg = fn (CGRectNull, 1 << 3 /* IncludingWindow */, (uint32_t) window.windowNumber, 1 /* IgnoreFraming */);
    if (cg == nullptr)
        return {};

    const auto area = peer->getComponent().getLocalArea (&comp, comp.getLocalBounds());
    const NSRect inWindow = [root convertRect: NSMakeRect (area.getX(), area.getY(), area.getWidth(), area.getHeight()) toView: nil];
    const auto frame = window.frame.size;
    const double scale = (double) CGImageGetWidth (cg) / juce::jmax (1.0, (double) frame.width);
    const CGRect crop = CGRectMake (inWindow.origin.x * scale, (frame.height - inWindow.origin.y - inWindow.size.height) * scale,
                                    inWindow.size.width * scale, inWindow.size.height * scale);
    CGImageRef part = CGImageCreateWithImageInRect (cg, crop);
    CGImageRelease (cg);
    if (part == nullptr)
        return {};

    const auto srcW = (int) CGImageGetWidth (part), srcH = (int) CGImageGetHeight (part);
    const auto outW = juce::jmin (srcW, thumbnailMaxWidth);
    const auto outH = juce::jmax (1, srcH * outW / juce::jmax (1, srcW));
    juce::Image img (juce::Image::ARGB, outW, outH, true);
    {
        juce::Image::BitmapData bd (img, juce::Image::BitmapData::writeOnly);
        auto cs = CGColorSpaceCreateDeviceRGB();
        auto ctx = CGBitmapContextCreate (bd.data, (size_t) outW, (size_t) outH, 8, (size_t) bd.lineStride, cs,
                                          (uint32_t) kCGImageAlphaPremultipliedFirst | (uint32_t) kCGBitmapByteOrder32Little);
        CGColorSpaceRelease (cs);
        if (ctx != nullptr)
        {
            CGContextSetInterpolationQuality (ctx, kCGInterpolationHigh);
            CGContextDrawImage (ctx, CGRectMake (0, 0, outW, outH), part);
            CGContextRelease (ctx);
        }
    }
    CGImageRelease (part);
    return img;
}

//==============================================================================
/** Invisible window hosting the editor just long enough for it to draw once. */
class PluginThumbnails::OffscreenCapture final : public juce::Component,
                                                 private juce::Timer
{
public:
    OffscreenCapture (PluginThumbnails& o, juce::AudioPluginInstance& p, juce::AudioProcessorEditor* ed)
        : owner (o), plugin (p), editor (ed)
    {
        setOpaque (true);
        addAndMakeVisible (editor.get());
        setSize (editor->getWidth(), editor->getHeight());
        // opaque but far off screen: with alpha 0 the window server composites nothing and the
        // editors that draw with Metal/OpenGL can't be captured
        addToDesktop (juce::ComponentPeer::windowIsTemporary | juce::ComponentPeer::windowIgnoresMouseClicks);
        setTopLeftPosition (-30000, -30000);
        setVisible (true);
        startTimer (700);  // plugins often draw their first frame from a timer
    }

    ~OffscreenCapture() override
    {
        stopTimer();
        editor = nullptr;  // delete the editor before the window
    }

    const juce::AudioPluginInstance* getPlugin() const noexcept { return &plugin; }

    void paint (juce::Graphics& g) override { g.fillAll (juce::Colours::black); }

private:
    void timerCallback() override
    {
        owner.captureFrom (&plugin, *editor);

        // some editors (some vendors) draw their first frame late, more so while a session loads
        if (looksBlank (owner.find (&plugin).image) && ++attempts < 6)
            return;

        stopTimer();

        // delete ourselves asynchronously (we are owned by owner.pending)
        juce::MessageManager::callAsync ([&o = owner, self = this]
        {
            o.pending.removeObject (self);
        });
    }

    PluginThumbnails& owner;
    juce::AudioPluginInstance& plugin;
    std::unique_ptr<juce::AudioProcessorEditor> editor;
    int attempts = 0;
};

//==============================================================================
PluginThumbnails& PluginThumbnails::get()
{
    static PluginThumbnails instance;
    return instance;
}

PluginThumbnails::Entry PluginThumbnails::find (const juce::AudioPluginInstance* p) const
{
    if (auto it = entries.find (p); it != entries.end())
        return it->second;

    return {};
}

void PluginThumbnails::captureFrom (const juce::AudioPluginInstance* p, juce::Component& editor)
{
    auto img = renderNative (editor);

    if (looksBlank (img))
        if (auto ws = renderFromWindowServer (editor); ws.isValid() && ! looksBlank (ws))
            img = ws;

    if (img.isValid())
        entries[p] = { img, nextVersion++ };
}

void PluginThumbnails::requestOffscreen (juce::AudioPluginInstance& p)
{
    for (auto* c : pending)
        if (c->getPlugin() == &p)
            return;

    if (! p.hasEditor() || p.getActiveEditor() != nullptr)
        return;

    if (sandbox::SandboxedPlugin::isSandboxed (&p))
        return;   // its editor lives in another process: creating one would open the plugin's window

    if (auto* ed = p.createEditorAndMakeActive())
        pending.add (new OffscreenCapture (*this, p, ed));
}

void PluginThumbnails::cancelOffscreen (const juce::AudioPluginInstance* p)
{
    for (int i = pending.size(); --i >= 0;)
        if (pending[i]->getPlugin() == p)
            pending.remove (i);
}

void PluginThumbnails::forget (const juce::AudioPluginInstance* p)
{
    cancelOffscreen (p);
    entries.erase (p);
}

void PluginThumbnails::reset()
{
    pending.clear();
    entries.clear();
}

void PluginThumbnails::drawCover (juce::Graphics& g, const juce::Image& img, juce::Rectangle<float> area, float opacity)
{
    const auto ib = img.getBounds().toFloat();
    const auto scale = juce::jmax (area.getWidth() / ib.getWidth(), area.getHeight() / ib.getHeight());
    auto src = juce::Rectangle<float> (area.getWidth() / scale, area.getHeight() / scale)
                   .withCentre ({ ib.getCentreX(), ib.getY() + ib.getHeight() * 0.42f });
    src = src.constrainedWithin (ib);

    juce::Graphics::ScopedSaveState ss (g);
    juce::Path clip;
    clip.addRoundedRectangle (area, 3.0f);
    g.reduceClipRegion (clip);
    g.setOpacity (opacity);
    g.drawImage (img, juce::roundToInt (area.getX()), juce::roundToInt (area.getY()), juce::roundToInt (area.getWidth()), juce::roundToInt (area.getHeight()),
                 (int) src.getX(), (int) src.getY(), (int) src.getWidth(), (int) src.getHeight());
}

bool PluginThumbnails::looksBlank (const juce::Image& img)
{
    if (! img.isValid())
        return true;

    float lo = 1.0f, hi = 0.0f;

    for (int y = 0; y < 16; ++y)
        for (int x = 0; x < 16; ++x)
        {
            const auto b = img.getPixelAt ((x * 2 + 1) * img.getWidth() / 32, (y * 2 + 1) * img.getHeight() / 32).getBrightness();
            lo = juce::jmin (lo, b);
            hi = juce::jmax (hi, b);
        }

    return hi - lo < 0.03f;
}

static void collectViewClasses (NSView* v, juce::StringArray& out, int depth)
{
    if (v == nil || depth > 6)
        return;

    out.addIfNotAlreadyThere (juce::String (NSStringFromClass ([v class]).UTF8String));

    for (NSView* sub in v.subviews)
        collectViewClasses (sub, out, depth + 1);
}

juce::String PluginThumbnails::describeEditor (juce::Component& c)
{
    juce::String s = typeid (c).name();

    if (dynamic_cast<juce::GenericAudioProcessorEditor*> (&c) != nullptr)
        s << " [JUCE GENERIC]";

    juce::StringArray classes;

    if (auto* peer = c.getPeer())
        collectViewClasses ((NSView*) peer->getNativeHandle(), classes, 0);

    if (classes.joinIntoString (" ").containsIgnoreCase ("AUGenericView"))
        s << " [AU GENERIC VIEW]";

    return s + "  views: " + classes.joinIntoString (", ");
}

//==============================================================================
static juce::Image imageFromCG (CGImageRef cg)
{
    if (cg == nullptr) return {};
    const auto w = (int) CGImageGetWidth (cg), h = (int) CGImageGetHeight (cg);
    juce::Image img (juce::Image::ARGB, w, h, true);
    juce::Image::BitmapData bd (img, juce::Image::BitmapData::writeOnly);
    auto cs = CGColorSpaceCreateDeviceRGB();
    auto ctx = CGBitmapContextCreate (bd.data, (size_t) w, (size_t) h, 8, (size_t) bd.lineStride, cs,
                                      (uint32_t) kCGImageAlphaPremultipliedFirst | (uint32_t) kCGBitmapByteOrder32Little);
    CGColorSpaceRelease (cs);
    if (ctx == nullptr) return {};
    CGContextDrawImage (ctx, CGRectMake (0, 0, w, h), cg);
    CGContextRelease (ctx);
    return img;
}

juce::Image PluginThumbnails::renderForTests (juce::Component& comp, int method)
{
    if (method == 0)
        return renderNative (comp);
    if (method == 3)
        return renderFromWindowServer (comp);

    auto* peer = comp.getPeer();
    if (peer == nullptr) return {};
    auto* root = (NSView*) peer->getNativeHandle();
    const auto area = peer->getComponent().getLocalArea (&comp, comp.getLocalBounds());

    if (method == 1)
    {
        if (root.layer == nil) return {};
        const int w = area.getWidth(), h = area.getHeight();
        juce::Image img (juce::Image::ARGB, w, h, true);
        juce::Image::BitmapData bd (img, juce::Image::BitmapData::writeOnly);
        auto cs = CGColorSpaceCreateDeviceRGB();
        auto ctx = CGBitmapContextCreate (bd.data, (size_t) w, (size_t) h, 8, (size_t) bd.lineStride, cs,
                                          (uint32_t) kCGImageAlphaPremultipliedFirst | (uint32_t) kCGBitmapByteOrder32Little);
        CGColorSpaceRelease (cs);
        if (ctx == nullptr) return {};
        CGContextTranslateCTM (ctx, -area.getX(), h + area.getY());
        CGContextScaleCTM (ctx, 1, -1);
        [root.layer renderInContext: ctx];
        CGContextRelease (ctx);
        return img;
    }

    using Fn = CGImageRef (*) (CGRect, uint32_t, uint32_t, uint32_t);
    static auto fn = (Fn) dlsym (RTLD_DEFAULT, "CGWindowListCreateImage");
    if (fn == nullptr || root.window == nil) return {};
    auto cg = fn (CGRectNull, 1 << 3 /* IncludingWindow */, (uint32_t) root.window.windowNumber, 1 /* BoundsIgnoreFraming */);
    auto img = imageFromCG (cg);
    if (cg != nullptr) CGImageRelease (cg);
    return img;
}

static void collectLayers (CALayer* l, juce::StringArray& out, int depth)
{
    if (l == nil || depth > 8) return;
    out.addIfNotAlreadyThere (juce::String (NSStringFromClass ([l class]).UTF8String));
    for (CALayer* sub in l.sublayers) collectLayers (sub, out, depth + 1);
}

juce::String PluginThumbnails::describeLayers (juce::Component& c)
{
    juce::StringArray classes;
    if (auto* peer = c.getPeer())
        collectLayers (((NSView*) peer->getNativeHandle()).layer, classes, 0);
    return classes.joinIntoString (", ");
}

} // namespace stagerack
