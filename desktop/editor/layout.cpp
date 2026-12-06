// layout.cpp - parses layout.json (ui/peacock_desktop.py) into the editor's page model.
//
// SPDX-License-Identifier: MIT

#include "layout.h"

#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/platform/iplatformbitmap.h"
#include "vstgui/lib/platform/platformfactory.h"

#include "rapidjson/document.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace peacock::editor {

using namespace VSTGUI;

void Image::draw(CDrawContext* context, const CRect& where, int frame, float alpha) const
{
    frame = std::clamp(frame, 0, frames - 1);
    CBitmap* b = bitmap.get();
    if (!tiles.empty())
    {
        b = tiles[(size_t)(frame / framesPerTile)].get();
        frame %= framesPerTile;
    }
    if (!b) return;
    // a frame's height in the file may be rounded (h x scale): step by the file's own frame height
    CRect r(where.left, where.top, where.left + w, where.top + frameH);
    b->draw(context, r, CPoint(0, frame * frameH), alpha);
}

int Image::frameFor(double normalised) const
{
    return std::clamp((int)std::lround(normalised * (frames - 1)), 0, frames - 1);
}

CColor parseColour(const std::string& s)
{
    unsigned long v = s.size() == 8 ? std::strtoul(s.c_str(), nullptr, 16) : 0xffff00ffUL;
    return CColor((uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v, (uint8_t)(v >> 24));
}

namespace {

using rapidjson::Value;

#if defined(_WIN32)
// Direct2D draws no bitmap past 16384 px a side, and older graphics cards stop sooner. The knob
// strips (95 frames of 240 px at 2x) are 22800 px tall.
constexpr int kMaxStripPixels = 8192;
#else
constexpr int kMaxStripPixels = 0;   // Core Graphics has no such limit: never tiled
#endif

// Holds a strip taller than kMaxStripPixels as tiles of whole frames. False if it cannot.
bool tile(Image& im, const PlatformBitmapPtr& whole, double scale)
{
    const CPoint px = whole->getSize();   // in pixels
    const int fh = (int)std::lround(px.y / im.frames);
    if (fh <= 0 || fh * im.frames != (int)std::lround(px.y) || fh > kMaxStripPixels) return false;
    const int per = std::max(1, kMaxStripPixels / fh);
    auto src = whole->lockPixels(true);
    if (!src) return false;
    std::vector<SharedPointer<CBitmap>> tiles;
    for (int first = 0; first < im.frames; first += per)
    {
        const int n = std::min(per, im.frames - first);
        auto t = getPlatformFactory().createBitmap(CPoint(px.x, (double)(n * fh)));
        if (!t) return false;
        {
            auto dst = t->lockPixels(true);
            if (!dst || dst->getPixelFormat() != src->getPixelFormat()) return false;
            const size_t row = std::min(src->getBytesPerRow(), dst->getBytesPerRow());
            for (int y = 0; y < n * fh; ++y)
                std::memcpy(dst->getAddress() + (size_t)y * dst->getBytesPerRow(),
                            src->getAddress() + (size_t)(first * fh + y) * src->getBytesPerRow(), row);
        }   // unlocking hands the pixels to the bitmap
        t->setScaleFactor(scale);
        tiles.push_back(makeOwned<CBitmap>(t));
    }
    im.tiles = std::move(tiles);
    im.framesPerTile = per;
    return true;
}

struct Bad
{
    std::string what;
};

const Value& get(const Value& o, const char* key)
{
    if (!o.IsObject() || !o.HasMember(key)) throw Bad {std::string("missing \"") + key + "\""};
    return o[key];
}

double num(const Value& v)
{
    if (!v.IsNumber()) throw Bad {"a number expected"};
    return v.GetDouble();
}

int whole(const Value& v)
{
    if (!v.IsInt()) throw Bad {"an integer expected"};
    return v.GetInt();
}

std::string str(const Value& v)
{
    if (!v.IsString()) throw Bad {"a string expected"};
    return v.GetString();
}

const Value& arr(const Value& v, size_t size = 0)
{
    if (!v.IsArray() || (size && v.Size() != size)) throw Bad {"an array expected"};
    return v;
}

CRect rect(const Value& v)
{
    const Value& a = arr(v, 4);
    const double x = num(a[0]), y = num(a[1]);
    return CRect(x, y, x + num(a[2]), y + num(a[3]));
}

CRect rectIn(const Value& o, const char* key) { return rect(get(o, key)); }

When when(const Value& v)
{
    When w;
    if (v.IsNull()) return w;
    const Value& a = arr(v, 3);
    w.param = whole(a[0]);
    w.choice = whole(a[1]);
    w.choices = whole(a[2]);
    return w;
}

Style style(const Value& o)
{
    Style s;
    s.font = makeOwned<CFontDesc>(str(get(o, "font")).c_str(), num(get(o, "em")));
    s.height = num(get(o, "height"));
    s.ascent = num(get(o, "ascent"));
    s.colour = parseColour(str(get(o, "colour")));
    const std::string j = str(get(o, "just"));
    if (j.find("right") != std::string::npos)
        s.align = Style::Align::Right;
    else if (j.find("horizontallyCentred") != std::string::npos || j == "centred")
        s.align = Style::Align::Centre;
    if (j.find("top") != std::string::npos)
        s.vertical = Style::Vertical::Top;
    else if (j.find("bottom") != std::string::npos)
        s.vertical = Style::Vertical::Bottom;
    s.upper = str(get(o, "case")) == "Upper Case";
    return s;
}

struct Parser
{
    const std::string& folder;
    Layout& out;

    const Image* image(const Value& v)
    {
        const std::string file = str(v);
        auto it = out.images.find(file);
        if (it == out.images.end()) throw Bad {"\"" + file + "\" is not in images"};
        return &it->second;
    }

    void images(const Value& o)
    {
        if (!o.IsObject()) throw Bad {"images: an object expected"};
        for (auto m = o.MemberBegin(); m != o.MemberEnd(); ++m)
        {
            const std::string file = m->name.GetString();
            Image im;
            im.frames = whole(get(m->value, "frames"));
            im.w = num(get(m->value, "w"));
            im.h = num(get(m->value, "h"));
            const double scale = num(get(m->value, "scale"));
            const std::string path = folder + "/" + file;
            auto platform = getPlatformFactory().createBitmapFromPath(path.c_str());
            if (!platform) throw Bad {"cannot read " + file};
            platform->setScaleFactor(scale);
            im.bitmap = makeOwned<CBitmap>(platform);
            const CPoint size = im.bitmap->getSize();
            if (std::abs(size.x - im.w) > 1 || std::abs(size.y / im.frames - im.h) > 1)
                throw Bad {file + " does not match its frames and size"};
            im.frameH = size.y / im.frames;
            if (kMaxStripPixels > 0 && platform->getSize().y > kMaxStripPixels)
            {
                if (!tile(im, platform, scale)) throw Bad {"cannot split " + file + " into tiles this computer can draw"};
                im.bitmap = nullptr;   // the tiles hold its pixels
            }
            out.images.emplace(file, std::move(im));
        }
    }

    Slot slot(const Value& o)
    {
        Slot s;
        s.param = whole(get(o, "param"));
        const std::string kind = str(get(o, "kind"));
        if (kind == "knob") s.kind = SlotKind::Knob;
        else if (kind == "menu") s.kind = SlotKind::Menu;
        else if (kind == "toggle") s.kind = SlotKind::Toggle;
        else if (kind == "press") s.kind = SlotKind::Press;
        else if (kind == "radio") s.kind = SlotKind::Radio;
        else throw Bad {"unknown slot kind " + kind};
        s.bipolar = get(o, "bipolar").IsTrue();
        s.rect = rectIn(o, "rect");
        s.note = str(get(o, "note"));
        s.dormant = str(get(o, "dormant"));
        s.when = when(get(o, "when"));
        const Value& im = get(o, "images");
        if (s.kind == SlotKind::Knob || s.kind == SlotKind::Menu) s.strip = image(get(im, "strip"));
        if (s.kind == SlotKind::Toggle || s.kind == SlotKind::Press)
        {
            s.on = image(get(im, "on"));
            s.off = image(get(im, "off"));
        }
        if (s.kind == SlotKind::Radio)
            for (const Value& g : arr(get(im, "segments")).GetArray())
                s.segments.push_back({num(get(g, "x")), num(get(g, "w")), image(get(g, "on")), image(get(g, "off"))});
        if (!s.dormant.empty()) s.seat = image(get(im, "dormant"));
        return s;
    }

    Page page(const Value& o)
    {
        Page p;
        p.name = str(get(o, "name"));
        p.bg = image(get(o, "bg"));
        for (const Value& h : arr(get(o, "headers")).GetArray()) p.headers.push_back({image(get(h, "image")), rectIn(h, "rect")});
        for (const Value& v : arr(get(o, "viz")).GetArray())
        {
            Viz z;
            z.image = image(get(v, "image"));
            z.rect = rectIn(v, "rect");
            z.param = get(v, "param").IsNull() ? -1 : whole(get(v, "param"));
            z.when = when(get(v, "when"));
            p.viz.push_back(z);
        }
        for (const Value& r : arr(get(o, "readouts")).GetArray())
            p.readouts.push_back({whole(get(r, "param")), rectIn(r, "rect"), style(get(r, "style")), when(get(r, "when"))});
        for (const Value& s : arr(get(o, "slots")).GetArray()) p.slots.push_back(slot(s));
        if (o.HasMember("files") && !o["files"].IsNull())
        {
            p.files.present = true;
            p.files.list = rectIn(o["files"], "list");
            p.files.panel = rectIn(o["files"], "panel");
        }
        if (o.HasMember("markers") && !o["markers"].IsNull())
        {
            const Value& m = o["markers"];
            p.markers.present = true;
            p.markers.rect = rectIn(m, "rect");
            p.markers.x0 = num(get(m, "x0"));
            p.markers.x1 = num(get(m, "x1"));
            for (const Value& v : arr(get(m, "params")).GetArray()) p.markers.params.push_back(whole(v));
            for (const Value& v : arr(get(m, "loop")).GetArray()) p.markers.loop.push_back(v.IsTrue());
            if (p.markers.params.size() != p.markers.loop.size() || p.markers.x1 <= p.markers.x0)
                throw Bad {"markers: params and loop differ"};
        }
        return p;
    }

    void layout(const Value& d)
    {
        out.name = str(get(d, "name"));
        out.tagline = str(get(d, "tagline"));
        out.spec = str(get(d, "spec"));
        const Value& pg = arr(get(d, "page"), 2);
        out.page = CPoint(num(pg[0]), num(pg[1]));

        const Value& sl = get(d, "slot");
        out.slot.focus = rectIn(sl, "focus");
        out.slot.knob = rectIn(sl, "knob");
        out.slot.name = rectIn(sl, "name");
        out.slot.value = rectIn(sl, "value");
        out.slot.radioName = rectIn(sl, "radioName");
        out.slot.radioY = num(get(sl, "radioY"));
        out.slot.radioH = num(get(sl, "radioH"));

        const Value& st = get(d, "styles");
        out.styles.name = style(get(st, "name"));
        out.styles.value = style(get(st, "value"));
        out.styles.note = style(get(st, "note"));
        out.styles.dormantName = style(get(st, "dormantName"));
        out.styles.dormantNote = style(get(st, "dormantNote"));

        const Value& ch = get(d, "chrome");
        out.chrome.top = parseColour(str(get(ch, "top")));
        out.chrome.bottom = parseColour(str(get(ch, "bottom")));
        out.chrome.name = parseColour(str(get(ch, "name")));
        out.chrome.value = parseColour(str(get(ch, "value")));
        out.chrome.caption = parseColour(str(get(d, "caption")));
        out.chrome.key = parseColour(str(get(d, "key")));
        for (const Value& c : arr(get(d, "ramp")).GetArray()) out.chrome.ramp.push_back(parseColour(str(c)));
        const Value& f = get(d, "fonts");
        out.chrome.titleFont = str(get(f, "title"));
        out.chrome.uiFont = str(get(f, "ui"));
        out.chrome.uiRegularFont = str(get(f, "uiRegular"));
        out.chrome.uiLightFont = str(get(f, "uiLight"));

        images(get(d, "images"));
        for (const Value& p : arr(get(d, "pages")).GetArray()) out.pages.push_back(page(p));
        if (out.pages.empty()) throw Bad {"no pages"};
        const Value& dice = get(d, "dice");
        out.dicePress = whole(get(dice, "press"));
        out.diceMode = whole(get(dice, "mode"));
    }
};

}  // namespace

std::unique_ptr<Layout> loadLayout(const std::string& folder, std::string& error)
{
#if defined(_WIN32)
    std::ifstream in(std::filesystem::u8path(folder + "/layout.json"), std::ios::binary);   // UTF-8, not the ANSI code page
#else
    std::ifstream in(folder + "/layout.json", std::ios::binary);
#endif
    if (!in)
    {
        error = "no " + folder + "/layout.json";
        return nullptr;
    }
    std::stringstream text;
    text << in.rdbuf();
    rapidjson::Document doc;
    doc.Parse(text.str().c_str());
    if (doc.HasParseError())
    {
        error = "layout.json is not valid JSON (offset " + std::to_string(doc.GetErrorOffset()) + ")";
        return nullptr;
    }
    auto out = std::make_unique<Layout>();
    try
    {
        Parser {folder, *out}.layout(doc);
    }
    catch (const Bad& b)
    {
        error = "layout.json: " + b.what;
        return nullptr;
    }
    return out;
}

}  // namespace peacock::editor
