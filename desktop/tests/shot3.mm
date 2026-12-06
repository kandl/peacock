// shot3.mm - draws a Peacock .vst3's editor offscreen, every page, to PNGs (macOS).
//
// SPDX-License-Identifier: MIT
//
// Opens the editor the way a host does (createView, attached to an NSView) in a window that is
// never put on screen, clicks along the tab bar, and saves each page it reaches. No DAW and no
// screen recording: the window's view draws itself into a bitmap.
//
//   shot3 <Name.vst3> <out-dir> [--program n] [--drop file.wav] [--notes a,b,c]
//
// Writes <out-dir>/page-<i>.png (i in the order the pages were reached, left to right) and prints
// one line per page with its share of non-background pixels. Exit 1 if the editor did not open.
//
// --drop, for a plugin that loads files: plays it in real time (512-frame blocks, 44.1 kHz) with
// the editor open, drops the WAV on the editor through AppKit's drag calls (the window moves under
// the mouse pointer, off screen, so the drop lands on a page), and prints the Status parameter's
// text each time it changes, with the time since the drop, until it settles. Then it holds
// --notes (default 48,55,60,64) for 2 s and prints the level and how far the sound moved from the
// same notes before the drop. Exit 1 if the file never loaded.

#import <Cocoa/Cocoa.h>

#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace Steinberg;
using namespace Steinberg::Vst;

// What AppKit hands a view in a drag: VSTGUI reads only the pasteboard.
@interface ShotDrag : NSObject
@property (strong) NSPasteboard* draggingPasteboard;
@end
@implementation ShotDrag
@end

namespace {

constexpr ParamID kProgramParam = 0x50000000;
constexpr double kPageW = 1280.0, kHeaderH = 76.0, kTabsH = 52.0;   // desktop/editor/editor.cpp

void pump(double seconds)
{
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:seconds]];
}

NSBitmapImageRep* capture(NSView* v)
{
    NSBitmapImageRep* rep = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
    [v cacheDisplayInRect:v.bounds toBitmapImageRep:rep];
    return rep;
}

// share of pixels that differ from the top-left pixel (the window's background)
double inked(NSBitmapImageRep* rep)
{
    const NSInteger w = rep.pixelsWide, h = rep.pixelsHigh;
    NSUInteger bg[4] = {}, px[4] = {};
    [rep getPixel:bg atX:0 y:h - 1];
    long n = 0, ink = 0;
    for (NSInteger y = 0; y < h; y += 4)
        for (NSInteger x = 0; x < w; x += 4, ++n)
        {
            [rep getPixel:px atX:x y:y];
            if (std::labs((long)px[0] - (long)bg[0]) + std::labs((long)px[1] - (long)bg[1]) + std::labs((long)px[2] - (long)bg[2]) > 24) ++ink;
        }
    return n ? (double)ink / n : 0.0;
}

// straight to the view under the point: a window that is not on screen gets no events from AppKit
void click(NSWindow* w, NSPoint p)
{
    NSView* target = [w.contentView hitTest:p];
    for (NSEventType t : {NSEventTypeLeftMouseDown, NSEventTypeLeftMouseUp})
    {
        NSEvent* e = [NSEvent mouseEventWithType:t location:p modifierFlags:0 timestamp:[[NSProcessInfo processInfo] systemUptime]
                                    windowNumber:w.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1.0];
        if (t == NSEventTypeLeftMouseDown) [target mouseDown:e];
        else [target mouseUp:e];
    }
}

// The plugin played block by block, as a host does in real time.
struct Player
{
    static constexpr int kBlock = 512;
    IAudioProcessor& proc;
    HostProcessData data;
    EventList events;
    ParameterChanges in, out;
    ProcessContext ctx {};
    int64_t pos = 0;

    // one block, with these notes struck (velocity 100) or released at its start; returns its sum of squares
    double block(const std::vector<int>& on, const std::vector<int>& off)
    {
        events.clear();
        for (int n : on) { Event e {}; e.type = Event::kNoteOnEvent; e.noteOn.pitch = (int16)n; e.noteOn.velocity = 100.0f / 127.0f; e.noteOn.noteId = -1; events.addEvent(e); }
        for (int n : off) { Event e {}; e.type = Event::kNoteOffEvent; e.noteOff.pitch = (int16)n; e.noteOff.noteId = -1; events.addEvent(e); }
        in.clearQueue();
        out.clearQueue();
        ctx = ProcessContext {};
        ctx.state = ProcessContext::kPlaying | ProcessContext::kTempoValid;
        ctx.sampleRate = 44100.0;
        ctx.tempo = 120.0;
        ctx.projectTimeSamples = pos;
        data.numSamples = kBlock;
        data.processContext = &ctx;
        data.inputEvents = &events;
        data.inputParameterChanges = &in;
        data.outputParameterChanges = &out;
        proc.process(data);
        pos += kBlock;
        double sum = 0.0;
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < kBlock; ++i) sum += (double)data.outputs[0].channelBuffers32[c][i] * data.outputs[0].channelBuffers32[c][i];
        return sum;
    }
    // notes held for `seconds`, then released and left to ring for 0.5 s; the output of the held part
    std::vector<float> play(const std::vector<int>& notes, double seconds)
    {
        std::vector<float> l;
        const int blocks = (int)(seconds * 44100.0 / kBlock);
        for (int b = 0; b < blocks; ++b)
        {
            block(b == 0 ? notes : std::vector<int>(), {});
            l.insert(l.end(), data.outputs[0].channelBuffers32[0], data.outputs[0].channelBuffers32[0] + kBlock);
            pump((double)kBlock / 44100.0);
        }
        block({}, notes);
        for (int b = 0; b < (int)(0.5 * 44100.0 / kBlock); ++b) { block({}, {}); pump((double)kBlock / 44100.0); }
        return l;
    }
};

double rmsDb(const std::vector<float>& x)
{
    double s = 0.0;
    for (float v : x) s += (double)v * v;
    return 10.0 * std::log10(s / std::max<size_t>(1, x.size()) + 1e-24);
}

// Plays, drops `wav` on the editor, follows Status until it settles. 0 if the file loaded.
int dropCheck(NSWindow* window, IComponent& component, IEditController& ctrl, const std::string& wav, const std::vector<int>& notes)
{
    FUnknownPtr<IAudioProcessor> proc(&component);
    component.activateBus(kAudio, kOutput, 0, true);
    if (component.getBusCount(kEvent, kInput) > 0) component.activateBus(kEvent, kInput, 0, true);
    ProcessSetup setup {kRealtime, kSample32, Player::kBlock, 44100.0};
    proc->setupProcessing(setup);
    component.setActive(true);
    proc->setProcessing(true);
    Player player {*proc};
    player.data.prepare(component, Player::kBlock, kSample32);

    ParamID status = 0;
    bool found = false;
    for (int32 i = 0; i < ctrl.getParameterCount(); ++i)
    {
        ParameterInfo pi {};
        if (ctrl.getParameterInfo(i, pi) != kResultOk) continue;
        std::string t;
        for (int k = 0; k < 128 && pi.title[k]; ++k) t += (char)pi.title[k];
        if (t == "Status") { status = pi.id; found = true; }
    }
    auto statusText = [&]() {
        if (!found) return std::string("(no Status parameter)");
        String128 s {};
        ctrl.getParamStringByValue(status, ctrl.getParamNormalized(status), s);
        std::string t;
        for (int k = 0; k < 128 && s[k]; ++k) t += s[k] < 0x80 ? (char)s[k] : '?';
        return t;
    };

    for (int b = 0; b < 40; ++b) { player.block({}, {}); pump((double)Player::kBlock / 44100.0); }   // the factory source settles
    const std::vector<float> before = player.play(notes, 2.0);

    // the window moves under the pointer so the drop lands at 40 % of its height, on the page
    const NSPoint m = [NSEvent mouseLocation];
    const NSSize size = window.frame.size;
    [window setFrameOrigin:NSMakePoint(m.x - size.width / 2, m.y - size.height * 0.4)];
    NSView* target = [window.contentView hitTest:NSMakePoint(size.width / 2, size.height * 0.4)];
    ShotDrag* drag = [ShotDrag new];
    drag.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
    [drag.draggingPasteboard writeObjects:@[[NSURL fileURLWithPath:[NSString stringWithUTF8String:wav.c_str()]]]];
    const auto t0 = std::chrono::steady_clock::now();
    [target performSelector:@selector(draggingEntered:) withObject:drag];
    const BOOL dropped = ((BOOL (*)(id, SEL, id))[target methodForSelector:@selector(performDragOperation:)])(target, @selector(performDragOperation:), drag);
    std::printf("drop %s on %s: %s\n", wav.c_str(), target.className.UTF8String, dropped ? "accepted" : "refused");

    std::string last = statusText();
    bool weaving = false, loaded = false;
    double settledAt = 0.0;
    for (;;)
    {
        player.block({}, {});
        pump((double)Player::kBlock / 44100.0);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const std::string now = statusText();
        if (now != last)
        {
            std::printf("  %6.0f ms  %s\n", ms, now.c_str());
            last = now;
            settledAt = ms;
            weaving = weaving || now.rfind("Weaving", 0) == 0;
            loaded = loaded || now.rfind("loaded", 0) == 0;
        }
        if ((ms - settledAt > 1500.0 && last.rfind("Weaving", 0) != 0) || ms > 20000.0) break;
    }
    std::printf("status settled %.0f ms after the drop (%s)\n", settledAt, weaving ? "a bank was woven" : "no Weaving seen");

    const std::vector<float> after = player.play(notes, 2.0);
    std::vector<float> d(after.size());
    for (size_t i = 0; i < d.size() && i < before.size(); ++i) d[i] = after[i] - before[i];
    std::printf("notes for 2 s: %.1f dB RMS before the drop, %.1f dB after; the difference %.1f dB\n", rmsDb(before),
                rmsDb(after), rmsDb(d));
    proc->setProcessing(false);
    component.setActive(false);
    return dropped && loaded ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv)
{
    @autoreleasepool
    {
        if (argc < 3)
        {
            std::fprintf(stderr, "usage: shot3 <Name.vst3> <out-dir> [--program n]\n");
            return 2;
        }
        const std::string plugin = argv[1], outDir = argv[2];
        [[NSFileManager defaultManager] createDirectoryAtPath:[NSString stringWithUTF8String:outDir.c_str()]
                                  withIntermediateDirectories:YES attributes:nil error:nil];
        int program = -1;
        std::string drop;
        std::vector<int> notes = {48, 55, 60, 64};
        for (int i = 3; i + 1 < argc; ++i)
        {
            const std::string a = argv[i];
            if (a == "--program") program = std::atoi(argv[++i]);
            else if (a == "--drop") drop = argv[++i];
            else if (a == "--notes")
            {
                notes.clear();
                for (const char* c = argv[++i]; *c;) { notes.push_back(std::atoi(c)); while (*c && *c != ',') ++c; if (*c) ++c; }
            }
        }

        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];

        std::string error;
        auto module = VST3::Hosting::Module::create(plugin, error);
        if (!module) { std::fprintf(stderr, "shot3: %s\n", error.c_str()); return 2; }
        HostApplication host;
        PluginContextFactory::instance().setPluginContext(&host);
        VST3::Hosting::PluginFactory factory = module->getFactory();
        factory.setHostContext(&host);
        IPtr<IComponent> component;
        for (const auto& ci : factory.classInfos())
            if (ci.category() == kVstAudioEffectClass) { component = factory.createInstance<IComponent>(ci.ID()); break; }
        if (!component || component->initialize(&host) != kResultOk) { std::fprintf(stderr, "shot3: no plugin\n"); return 2; }
        FUnknownPtr<IEditController> ctrl(component);
        if (!ctrl) { std::fprintf(stderr, "shot3: not a single-component effect\n"); return 2; }
        if (program >= 0)
        {
            ParameterInfo pi {};
            for (int32 i = 0; i < ctrl->getParameterCount(); ++i)
                if (ctrl->getParameterInfo(i, pi) == kResultOk && pi.id == kProgramParam && pi.stepCount > 0)
                    ctrl->setParamNormalized(kProgramParam, (double)program / pi.stepCount);
        }

        IPtr<IPlugView> view = owned(ctrl->createView(ViewType::kEditor));
        ViewRect r {};
        if (!view || view->isPlatformTypeSupported(kPlatformTypeNSView) != kResultTrue || view->getSize(&r) != kResultOk)
        {
            std::fprintf(stderr, "shot3: no editor\n");
            return 1;
        }
        const double w = r.getWidth(), h = r.getHeight(), zoom = w / kPageW;
        NSWindow* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, w, h) styleMask:NSWindowStyleMaskBorderless
                                                         backing:NSBackingStoreBuffered defer:NO];
        if (view->attached((__bridge void*)window.contentView, kPlatformTypeNSView) != kResultOk)
        {
            std::fprintf(stderr, "shot3: the editor did not attach\n");
            return 1;
        }
        pump(1.0);   // the file list and the 30 ms timer
        int result = 0;
        if (!drop.empty()) result = dropCheck(window, *component, *ctrl, drop, notes);

        // Click along the tab bar; a click that changes the picture reached a page not seen yet.
        std::vector<NSData*> seen;
        auto keep = [&]() {
            NSBitmapImageRep* rep = capture(window.contentView);
            NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            for (NSData* d : seen)
                if ([d isEqualToData:png]) return;
            pump(0.5);
            rep = capture(window.contentView);
            png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            const std::string path = outDir + "/page-" + std::to_string(seen.size()) + ".png";
            if (![png writeToFile:[NSString stringWithUTF8String:path.c_str()] atomically:YES])
            {
                std::fprintf(stderr, "shot3: cannot write %s\n", path.c_str());
                result = 1;
            }
            std::printf("%s  %ld x %ld  inked %.0f %%\n", path.c_str(), (long)rep.pixelsWide, (long)rep.pixelsHigh,
                        100.0 * inked(rep));
            seen.push_back(png);
        };
        keep();
        const double tabY = h - (kHeaderH + kTabsH / 2) * zoom;   // window coordinates: origin bottom left
        // twice: a click right after a page change is sometimes lost
        for (int sweep = 0; sweep < 2; ++sweep)
            for (double x = 34; x < kPageW - 20; x += 10)
            {
                click(window, NSMakePoint(x * zoom, tabY));
                pump(0.1);
                keep();
            }

        view->removed();
        view = nullptr;
        component->terminate();
        std::printf("pages: %zu\n", seen.size());
        return result;
    }
}
