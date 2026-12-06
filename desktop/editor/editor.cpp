// editor.cpp - the desktop editor: the MPC's pages under a header and a row of tabs (docs/VST3.md).
//
// SPDX-License-Identifier: MIT
//
// The window is laid out in the MPC's page units: a 76-unit header (name, programs, Dice, zoom), a
// 52-unit row of page tabs, then the 1280 x 628 page itself. CFrame's zoom scales all of it; the
// art is drawn at 2x, so it stays sharp up to 150 % on a Retina screen.
//
// A timer (every 30 ms) pulls the values the plugin changed itself (Adapter::pullReportedValues:
// Dice, programs, the viz values) and lets every view on the page redraw what changed.

#include "controls.h"
#include "files.h"
#include "layout.h"

#include "../../shared/peacock/desktop.h"

#include "adapter.h"

#include "public.sdk/source/vst/vstguieditor.h"
#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cframe.h"
#include "vstgui/lib/cgraphicspath.h"
#include "vstgui/lib/cvstguitimer.h"
#include "vstgui/lib/controls/coptionmenu.h"
#include "vstgui/lib/events.h"
#include "vstgui/lib/platform/iplatformfont.h"
#include "vstgui/lib/platform/platformfactory.h"
#if defined(_WIN32)
#include "vstgui/lib/platform/win32/win32factory.h"
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>

namespace peacock::editor {

namespace {

constexpr double kHeaderH = 76.0;
constexpr double kTabsH = 52.0;
constexpr double kZooms[] = {0.5, 0.625, 0.75, 0.875, 1.0, 1.25, 1.5};
constexpr double kDefaultZoom = 0.75;

// The zoom the user chose last, for every Peacock window on this computer: in
// ~/Library/Application Support/Peacock on macOS, %APPDATA%\Peacock on Windows.
#if defined(_WIN32)
std::filesystem::path zoomFile()
{
    const wchar_t* appData = _wgetenv(L"APPDATA");
    return appData && appData[0] ? std::filesystem::path(appData) / L"Peacock" / L"editor-zoom.txt" : std::filesystem::path();
}
#else
std::filesystem::path zoomFile()
{
    const char* home = std::getenv("HOME");
    return home ? std::filesystem::path(std::string(home) + "/Library/Application Support/Peacock/editor-zoom.txt")
                : std::filesystem::path();
}
#endif

double savedZoom()
{
    double z = kDefaultZoom;
    const std::filesystem::path path = zoomFile();
    if (path.empty()) return kDefaultZoom;
    std::ifstream in(path);
    if (in) in >> z;
    for (double allowed : kZooms)
        if (std::abs(allowed - z) < 1e-6) return allowed;
    return kDefaultZoom;
}

void saveZoom(double z)
{
    const std::filesystem::path path = zoomFile();
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directory(path.parent_path(), ec);
    std::ofstream(path) << z << "\n";
}

// "SHIM Shimmer Hall" -> {"SHIM", "Shimmer Hall"}; "Init" -> {"", "Init"}
std::pair<std::string, std::string> splitProgram(const std::string& name)
{
    const size_t sp = name.find(' ');
    if (sp == std::string::npos || sp == 0) return {std::string(), name};
    const std::string tag = name.substr(0, sp);
    for (char c : tag)
        if (!(std::isupper((unsigned char)c) || std::isdigit((unsigned char)c))) return {std::string(), name};
    return {tag, name.substr(sp + 1)};
}

void triangle(CDrawContext* c, const CPoint& centre, double size, bool right, CColor colour)
{
    CDrawContext::PointList pts;
    const double s = size / 2;
    if (right)
        pts = {CPoint(centre.x - s * 0.6, centre.y - s), CPoint(centre.x + s * 0.7, centre.y),
               CPoint(centre.x - s * 0.6, centre.y + s)};
    else
        pts = {CPoint(centre.x + s * 0.6, centre.y - s), CPoint(centre.x - s * 0.7, centre.y),
               CPoint(centre.x + s * 0.6, centre.y + s)};
    c->setFillColor(colour);
    c->drawPolygon(pts, kDrawFilled);
}

void caret(CDrawContext* c, const CPoint& centre, CColor colour)
{
    CDrawContext::PointList pts = {CPoint(centre.x - 5, centre.y - 2.5), CPoint(centre.x + 5, centre.y - 2.5),
                                   CPoint(centre.x, centre.y + 3.5)};
    c->setFillColor(colour);
    c->drawPolygon(pts, kDrawFilled);
}

}  // namespace

class Editor;

// ------------------------------------------------------------------------------------- HeaderBar

class HeaderBar : public CView, public Live
{
public:
    HeaderBar(Editor& editor, Model& model, const CRect& r);
    void refresh() override;
    void draw(CDrawContext* c) override;
    void onMouseDownEvent(MouseDownEvent& e) override;
    void onMouseMoveEvent(MouseMoveEvent& e) override;
    void onMouseExitEvent(MouseExitEvent& e) override;

private:
    enum class Area { None, Prev, Program, Next, Dice, DiceMode, Zoom };
    Area areaAt(CPoint p) const;
    CRect rect(Area a) const;
    int program() const;
    void programMenu();
    void diceModeMenu();
    void zoomMenu();

    Editor& editor_;
    Model& model_;
    SharedPointer<CFontDesc> title_, ui_, small_, regular_;
    Area hot_ = Area::None;
    int shownProgram_ = -1, shownMode_ = -1;
    double shownZoom_ = 0.0;
    bool diceFlash_ = false;
};

// ---------------------------------------------------------------------------------------- TabBar

class TabBar : public CView
{
public:
    TabBar(Editor& editor, Model& model, const CRect& r);
    void draw(CDrawContext* c) override;
    void onMouseDownEvent(MouseDownEvent& e) override;
    void onMouseMoveEvent(MouseMoveEvent& e) override;
    void onMouseExitEvent(MouseExitEvent& e) override;

private:
    int tabAt(CPoint p) const;

    Editor& editor_;
    Model& model_;
    SharedPointer<CFontDesc> font_;
    std::vector<CRect> tabs_;   // measured when drawn
    int hot_ = -1;
};

// ------------------------------------------------------------------------------------ MessageView

class MessageView : public CView
{
public:
    MessageView(const CRect& r, std::string text) : CView(r), text_(std::move(text)) {}
    void draw(CDrawContext* c) override
    {
        c->setFillColor(CColor(3, 6, 15));
        c->drawRect(getViewSize(), kDrawFilled);
        auto f = makeOwned<CFontDesc>("Helvetica", 22);
        CRect box = getViewSize();
        box.inset(40, 40);
        label(c, f, CColor(243, 247, 255), "The Peacock editor could not start.", CRect(box.left, box.top, box.right, box.top + 40),
              Align::Left);
        label(c, f, CColor(163, 180, 220), text_, CRect(box.left, box.top + 50, box.right, box.top + 90), Align::Left);
        label(c, f, CColor(127, 144, 191), "The plugin works; its parameters are in the host's generic editor.",
              CRect(box.left, box.top + 100, box.right, box.top + 140), Align::Left);
        setDirty(false);
    }

private:
    std::string text_;
};

// ---------------------------------------------------------------------------------------- Editor

class Editor : public Steinberg::Vst::VSTGUIEditor
{
public:
    Editor(vst3::Adapter* adapter, std::unique_ptr<Layout> layout, std::string error, double zoom)
    : VSTGUIEditor(static_cast<void*>(static_cast<Steinberg::Vst::EditController*>(adapter)), nullptr),
      adapter_(adapter), layout_(std::move(layout)), error_(std::move(error)), zoom_(zoom)
    {
        if (layout_) model_ = std::make_unique<Model>(*adapter_, *layout_);
        DesktopHooks* hooks = adapter_->core().hooks();
        if (layout_ && hooks && hooks->acceptsFiles())
        {
            folder_ = std::make_unique<Folder>(*hooks);
            folder_->start();
        }
        const CPoint s = logicalSize();
        Steinberg::ViewRect vr(0, 0, (Steinberg::int32)std::floor(s.x * zoom_), (Steinberg::int32)std::floor(s.y * zoom_));
        setRect(vr);
    }

    bool PLUGIN_API open(void* parent, const PlatformType& type) override
    {
        if (frame) return false;
        const CPoint s = logicalSize();
        frame = new CFrame(CRect(0, 0, s.x, s.y), this);
        frame->setBackgroundColor(layout_ ? layout_->chrome.bottom : CColor(3, 6, 15));
        if (layout_)
        {
            header_ = new HeaderBar(*this, *model_, CRect(0, 0, s.x, kHeaderH));
            frame->addView(header_);
            tabs_ = new TabBar(*this, *model_, CRect(0, kHeaderH, s.x, kHeaderH + kTabsH));
            frame->addView(tabs_);
            showPage(adapter_->editorPage);
        }
        else
        {
            frame->addView(new MessageView(CRect(0, 0, s.x, s.y), error_));
        }
        if (!frame->open(parent, type))
        {
            frame->forget();
            frame = nullptr;
            header_ = nullptr;
            tabs_ = nullptr;
            page_ = nullptr;
            return false;
        }
        sizeRequest_ = true;   // the host sizes the window from getSize(): no request while opening
        frame->setZoom(zoom_);
        sizeRequest_ = false;
        setIdleRate(30);
        return true;
    }

    void PLUGIN_API close() override
    {
        if (frame)
        {
            frame->removeAll(true);
            frame->close();
            frame = nullptr;
        }
        header_ = nullptr;
        tabs_ = nullptr;
        page_ = nullptr;
    }

    CMessageResult notify(CBaseObject* sender, const char* message) override
    {
        if (message == CVSTGUITimer::kMsgTimer && frame && model_)
        {
            adapter_->pullReportedValues();
            if (header_) header_->refresh();
            if (page_) page_->refresh();
        }
        return VSTGUIEditor::notify(sender, message);
    }

    // CFrame asks before it changes size (a zoom): the host resizes the window, then calls onSize
    bool beforeSizeChange(const CRect& newSize, const CRect&) override
    {
        if (sizeRequest_ || !plugFrame) return true;
        sizeRequest_ = true;
        Steinberg::ViewRect vr(0, 0, (Steinberg::int32)std::floor(newSize.getWidth()),
                               (Steinberg::int32)std::floor(newSize.getHeight()));
        const bool ok = plugFrame->resizeView(this, &vr) == Steinberg::kResultTrue;
        sizeRequest_ = false;
        return ok;
    }

    void showPage(int index)
    {
        if (!layout_ || !frame) return;
        index = std::clamp(index, 0, (int)layout_->pages.size() - 1);
        if (page_ && adapter_->editorPage == index) return;
        if (page_) frame->removeView(page_, true);
        adapter_->editorPage = index;
        const double top = kHeaderH + kTabsH;
        // a WAV dropped on any page loads; the page with the file browser then shows it
        auto dropped = [this]() {
            for (size_t i = 0; i < layout_->pages.size(); ++i)
                if (layout_->pages[i].files.present)
                {
                    frame->doAfterEventProcessing([this, i]() { showPage((int)i); });
                    return;
                }
        };
        page_ = new PageView(*model_, layout_->pages[(size_t)index],
                             CRect(0, top, layout_->page.x, top + layout_->page.y), folder_.get(), dropped);
        frame->addView(page_);
        if (tabs_) tabs_->invalid();
    }

    int page() const { return adapter_->editorPage; }
    double zoom() const { return zoom_; }

    void setZoom(double z)
    {
        if (!frame || z == zoom_) return;
        const double old = zoom_;
        zoom_ = z;
        if (!frame->setZoom(z))
        {
            zoom_ = old;   // the host refused the size
            return;
        }
        saveZoom(z);
    }

private:
    CPoint logicalSize() const
    {
        const double w = layout_ ? layout_->page.x : 1280.0;
        const double h = layout_ ? layout_->page.y : 628.0;
        return CPoint(w, kHeaderH + kTabsH + h);
    }

    vst3::Adapter* adapter_;
    std::unique_ptr<Layout> layout_;
    std::unique_ptr<Model> model_;
    std::unique_ptr<Folder> folder_;
    std::string error_;
    double zoom_;
    bool sizeRequest_ = false;
    HeaderBar* header_ = nullptr;
    TabBar* tabs_ = nullptr;
    PageView* page_ = nullptr;
};

// ------------------------------------------------------------------------------ HeaderBar bodies

HeaderBar::HeaderBar(Editor& editor, Model& model, const CRect& r) : CView(r), editor_(editor), model_(model)
{
    const Chrome& ch = model_.layout.chrome;
    title_ = makeOwned<CFontDesc>(ch.titleFont.c_str(), 26);
    ui_ = makeOwned<CFontDesc>(ch.uiFont.c_str(), 19);
    small_ = makeOwned<CFontDesc>(ch.uiFont.c_str(), 14);
    regular_ = makeOwned<CFontDesc>(ch.uiRegularFont.c_str(), 19);
}

CRect HeaderBar::rect(Area a) const
{
    const double y0 = 16, y1 = 60;
    switch (a)
    {
        case Area::Prev: return CRect(470, y0, 512, y1);
        case Area::Program: return CRect(518, y0, 862, y1);
        case Area::Next: return CRect(868, y0, 910, y1);
        case Area::Dice: return CRect(950, y0, 1046, y1);
        case Area::DiceMode: return CRect(1052, y0, 1150, y1);
        case Area::Zoom: return CRect(1170, y0, 1252, y1);
        case Area::None: break;
    }
    return CRect();
}

HeaderBar::Area HeaderBar::areaAt(CPoint p) const
{
    p.offset(-getViewSize().left, -getViewSize().top);
    for (Area a : {Area::Prev, Area::Program, Area::Next, Area::Dice, Area::DiceMode, Area::Zoom})
        if (rect(a).pointInside(p)) return a;
    return Area::None;
}

int HeaderBar::program() const
{
    const int n = model_.adapter.programCount();
    if (n < 2) return 0;
    const double v = model_.adapter.getParamNormalized(vst3::kProgramParam);
    return std::clamp((int)std::lround(v * (n - 1)), 0, n - 1);
}

void HeaderBar::refresh()
{
    const int prog = program();
    const int dm = model_.layout.diceMode;
    const int mode = model_.exists(dm) ? model_.index(dm, model_.value(dm)) : -1;
    const int dp = model_.layout.dicePress;
    const bool flash = model_.exists(dp) && model_.value(dp) >= 0.5;
    if (prog != shownProgram_ || mode != shownMode_ || editor_.zoom() != shownZoom_ || flash != diceFlash_)
    {
        shownProgram_ = prog;
        shownMode_ = mode;
        shownZoom_ = editor_.zoom();
        diceFlash_ = flash;
        invalid();
    }
}

void HeaderBar::draw(CDrawContext* c)
{
    const Layout& L = model_.layout;
    const Chrome& ch = L.chrome;
    const CRect v = getViewSize();
    c->setFillColor(ch.top);
    c->drawRect(v, kDrawFilled);
    c->setFrameColor(withAlpha(ch.key, 0x40));
    c->setLineWidth(1);
    c->drawLine(CPoint(v.left, v.bottom - 0.5), CPoint(v.right, v.bottom - 0.5));

    auto at = [&](Area a) {
        CRect r = rect(a);
        r.offset(v.left, v.top);
        return r;
    };
    const CColor dim = ch.caption, text = ch.value;
    auto boxFor = [&](Area a, bool accent = false) {
        const bool hot = hot_ == a;
        roundBox(c, at(a), withAlpha(accent ? ch.key : CColor(255, 255, 255), hot ? 0x22 : 0x0c),
                 withAlpha(ch.key, hot ? 0xbb : 0x55));
    };

    // the name and what it is
    const double nw = label(c, title_, ch.key, L.name, CRect(v.left + 28, v.top + 16, v.left + 440, v.top + 60), Align::Left);
    label(c, small_, dim, L.tagline, CRect(v.left + 28 + nw + 16, v.top + 16, v.left + 460, v.top + 60), Align::Left);

    // programs
    const int prog = program();
    shownProgram_ = prog;
    const int n = model_.adapter.programCount();
    boxFor(Area::Prev);
    boxFor(Area::Program);
    boxFor(Area::Next);
    triangle(c, at(Area::Prev).getCenter(), 14, false, hot_ == Area::Prev ? text : ch.name);
    triangle(c, at(Area::Next).getCenter(), 14, true, hot_ == Area::Next ? text : ch.name);
    CRect pr = at(Area::Program);
    pr.inset(14, 0);
    const auto [tag, rest] = splitProgram(model_.core().programName(prog));
    double x = pr.left;
    if (!tag.empty()) x += label(c, small_, ch.key, tag, CRect(x, pr.top, pr.right, pr.bottom), Align::Left) + 10;
    label(c, ui_, text, rest, CRect(x, pr.top, pr.right - 60, pr.bottom), Align::Left);
    char count[32];
    std::snprintf(count, sizeof count, "%d / %d", prog + 1, n);
    label(c, small_, dim, count, pr, Align::Right);

    // Dice
    const int dm = L.diceMode;
    if (model_.exists(L.dicePress))
    {
        boxFor(Area::Dice, true);
        if (diceFlash_) roundBox(c, at(Area::Dice), withAlpha(ch.key, 0x55), withAlpha(ch.key, 0xff));
        label(c, ui_, text, "DICE", at(Area::Dice), Align::Centre);
    }
    if (model_.exists(dm))
    {
        boxFor(Area::DiceMode);
        CRect r = at(Area::DiceMode);
        r.inset(12, 0);
        shownMode_ = model_.index(dm, model_.value(dm));
        label(c, regular_, ch.name, model_.entry(dm, shownMode_), CRect(r.left, r.top, r.right - 14, r.bottom), Align::Left);
        caret(c, CPoint(r.right - 4, r.getCenter().y), ch.name);
    }

    // zoom
    boxFor(Area::Zoom);
    CRect zr = at(Area::Zoom);
    zr.inset(12, 0);
    char z[16];
    std::snprintf(z, sizeof z, "%d %%", (int)std::lround(editor_.zoom() * 100));
    shownZoom_ = editor_.zoom();
    label(c, regular_, ch.name, z, CRect(zr.left, zr.top, zr.right - 14, zr.bottom), Align::Left);
    caret(c, CPoint(zr.right - 4, zr.getCenter().y), ch.name);
    setDirty(false);
}

void HeaderBar::onMouseDownEvent(MouseDownEvent& e)
{
    if (!e.buttonState.isLeft() && !e.buttonState.isRight()) return;
    e.consumed = true;
    e.ignoreFollowUpMoveAndUpEvents(true);
    const int n = model_.adapter.programCount();
    switch (areaAt(e.mousePosition))
    {
        case Area::Prev: model_.adapter.chooseProgram((program() + n - 1) % std::max(n, 1)); break;
        case Area::Next: model_.adapter.chooseProgram((program() + 1) % std::max(n, 1)); break;
        case Area::Program: programMenu(); break;
        case Area::Dice:
            if (e.buttonState.isRight()) diceModeMenu();
            else model_.set(model_.layout.dicePress, 1.0);   // the plugin rolls and sets it back to Off
            break;
        case Area::DiceMode: diceModeMenu(); break;
        case Area::Zoom: zoomMenu(); break;
        case Area::None: e.consumed = false; break;
    }
    invalid();
}

void HeaderBar::onMouseMoveEvent(MouseMoveEvent& e)
{
    const Area a = areaAt(e.mousePosition);
    if (a != hot_)
    {
        hot_ = a;
        invalid();
    }
}

void HeaderBar::onMouseExitEvent(MouseExitEvent& e)
{
    hot_ = Area::None;
    invalid();
    e.consumed = true;
}

void HeaderBar::programMenu()
{
    const int n = model_.adapter.programCount();
    const int current = program();
    COptionMenu* menu = newMenu();
    // tagged programs ("PAD Aurora Pad") go into one submenu per tag, in bank order
    std::vector<std::pair<std::string, COptionMenu*>> groups;
    for (int i = 0; i < n; ++i)
    {
        const auto parts = splitProgram(model_.core().programName(i));
        const std::string& tag = parts.first;
        const std::string& rest = parts.second;
        auto choose = [this, i]() {
            model_.adapter.chooseProgram(i);
            invalid();
        };
        if (tag.empty())
        {
            addAction(menu, rest, choose, i == current);
            continue;
        }
        auto it = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == tag; });
        if (it == groups.end())
        {
            groups.emplace_back(tag, newMenu());
            it = groups.end() - 1;
        }
        addAction(it->second, rest, choose, i == current);
    }
    if (!groups.empty()) menu->addSeparator();
    const std::string currentTag = splitProgram(model_.core().programName(current)).first;
    for (auto& [tag, sub] : groups)
    {
        CMenuItem* item = menu->addEntry(sub, tag.c_str());
        if (tag == currentTag) item->setChecked(true);
        sub->forget();
    }
    CRect r = rect(Area::Program);
    CPoint where(getViewSize().left + r.left, getViewSize().top + r.bottom + 4);
    localToFrame(where);
    popup(getFrame(), menu, where);
}

void HeaderBar::diceModeMenu()
{
    const int dm = model_.layout.diceMode;
    if (!model_.exists(dm)) return;
    COptionMenu* menu = newMenu();
    CMenuItem* title = menu->addEntry("A Dice press rolls");
    title->setIsTitle(true);
    const int current = model_.index(dm, model_.value(dm));
    for (int i = 0; i < model_.listSize(dm); ++i)
        addAction(menu, model_.entry(dm, i), [this, dm, i]() { model_.set(dm, model_.valueOf(dm, i)); invalid(); },
                  i == current);
    CRect r = rect(Area::DiceMode);
    CPoint where(getViewSize().left + r.left, getViewSize().top + r.bottom + 4);
    localToFrame(where);
    popup(getFrame(), menu, where);
}

void HeaderBar::zoomMenu()
{
    COptionMenu* menu = newMenu();
    for (double z : kZooms)
    {
        char t[16];
        std::snprintf(t, sizeof t, "%d %%", (int)std::lround(z * 100));
        addAction(menu, t, [this, z]() { editor_.setZoom(z); }, std::abs(z - editor_.zoom()) < 1e-6);
    }
    CRect r = rect(Area::Zoom);
    CPoint where(getViewSize().left + r.left, getViewSize().top + r.bottom + 4);
    localToFrame(where);
    popup(getFrame(), menu, where);
}

// --------------------------------------------------------------------------------- TabBar bodies

TabBar::TabBar(Editor& editor, Model& model, const CRect& r) : CView(r), editor_(editor), model_(model)
{
    font_ = makeOwned<CFontDesc>(model_.layout.chrome.uiFont.c_str(), 19);
}

void TabBar::draw(CDrawContext* c)
{
    const Chrome& ch = model_.layout.chrome;
    const CRect v = getViewSize();
    c->setFillColor(ch.bottom);
    c->drawRect(v, kDrawFilled);
    c->setFrameColor(withAlpha(ch.key, 0x28));
    c->setLineWidth(1);
    c->drawLine(CPoint(v.left, v.bottom - 0.5), CPoint(v.right, v.bottom - 0.5));
    tabs_.clear();
    double x = v.left + 28;
    c->setFont(font_);
    for (size_t i = 0; i < model_.layout.pages.size(); ++i)
    {
        const std::string& name = model_.layout.pages[i].name;
        const double w = c->getStringWidth(name.c_str()) + 40;
        const CRect r(x, v.top, x + w, v.bottom);
        tabs_.push_back(r);
        const bool active = (int)i == editor_.page();
        const CColor colour = active ? ch.value : (int)i == hot_ ? ch.name : ch.caption;
        label(c, font_, colour, name, r, Align::Centre);
        if (active)
        {
            c->setFillColor(ch.key);
            c->drawRect(CRect(r.left + 12, r.bottom - 4, r.right - 12, r.bottom - 1), kDrawFilled);
        }
        x += w + 6;
    }
    setDirty(false);
}

int TabBar::tabAt(CPoint p) const
{
    for (size_t i = 0; i < tabs_.size(); ++i)
        if (tabs_[i].pointInside(p)) return (int)i;
    return -1;
}

void TabBar::onMouseDownEvent(MouseDownEvent& e)
{
    if (!e.buttonState.isLeft()) return;
    const int i = tabAt(e.mousePosition);
    if (i < 0) return;
    e.consumed = true;
    e.ignoreFollowUpMoveAndUpEvents(true);
    editor_.showPage(i);
    invalid();
}

void TabBar::onMouseMoveEvent(MouseMoveEvent& e)
{
    const int i = tabAt(e.mousePosition);
    if (i != hot_)
    {
        hot_ = i;
        invalid();
    }
}

void TabBar::onMouseExitEvent(MouseExitEvent& e)
{
    hot_ = -1;
    invalid();
    e.consumed = true;
}

}  // namespace peacock::editor

namespace peacock::vst3 {

IPlugView* createEditor(Adapter* adapter)
{
    std::string error;
    const std::string folder = desktop::Core::resourceFolder();
#if defined(_WIN32)
    // The VST3 SDK sets Contents\Resources as VSTGUI's base path when the module loads, but
    // Win32Factory hands that path to the font loader without its trailing backslash, which then
    // looks in "...\ResourcesFonts". Set it again with the backslash, before any text is drawn,
    // so the faces in Resources\Fonts are found.
    if (!folder.empty())
        if (const auto* win = VSTGUI::getPlatformFactory().asWin32Factory())
        {
            std::string base = folder;
            for (char& ch : base) if (ch == '/') ch = '\\';
            win->setResourceBasePath(VSTGUI::UTF8String(base + "\\"));
        }
#endif
    auto layout = folder.empty() ? nullptr : editor::loadLayout(folder + "/UI", error);
    if (folder.empty()) error = "the plugin's Resources folder was not found";
    return new editor::Editor(adapter, std::move(layout), error, editor::savedZoom());
}

}  // namespace peacock::vst3
