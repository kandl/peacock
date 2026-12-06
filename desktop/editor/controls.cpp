// controls.cpp - the editor's views of one page (controls.h).
//
// SPDX-License-Identifier: MIT

#include "controls.h"
#include "files.h"

#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cframe.h"
#include "vstgui/lib/cgraphicspath.h"
#include "vstgui/lib/controls/coptionmenu.h"
#include "vstgui/lib/controls/ctextedit.h"
#include "vstgui/lib/cvstguitimer.h"
#include "vstgui/lib/events.h"
#include "vstgui/lib/platform/iplatformfont.h"
#include "vstgui/lib/platform/iplatformframe.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <memory>

#if defined(__APPLE__)
#include <objc/message.h>
#include <objc/runtime.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace peacock::editor {

namespace {

constexpr double kDragRange = 250.0;          // page units of vertical drag for the whole range
constexpr double kFineFactor = 10.0;          // Shift: ten times finer
constexpr double kWheelStep = 0.01;           // a wheel notch on a continuous control
constexpr auto kWheelRest = std::chrono::milliseconds(400);

std::string upper(std::string s)
{
    for (char& ch : s)
        if ((unsigned char)ch < 0x80) ch = (char)std::toupper((unsigned char)ch);
    return s;
}

// Gives the keyboard to the editor: its window becomes key and its view the first responder. Until
// then VSTGUI keeps the frame inactive and only remembers a focus request. A right-click changes
// neither, so a field opened from the context menu would leave the typing to the host, which in Live
// plays it as notes.
void takeKeyboard(CFrame* frame)
{
#if defined(__APPLE__)
    if (!frame || !frame->getPlatformFrame()) return;
    auto* view = static_cast<id>(frame->getPlatformFrame()->getPlatformRepresentation());
    if (!view) return;
    id window = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend)(view, sel_registerName("window"));
    if (!window) return;
    reinterpret_cast<void (*)(id, SEL)>(objc_msgSend)(window, sel_registerName("makeKeyWindow"));
    reinterpret_cast<BOOL (*)(id, SEL, id)>(objc_msgSend)(window, sel_registerName("makeFirstResponder:"), view);
#elif defined(_WIN32)
    // the frame's window takes the keyboard focus; the field's own edit control takes it from there
    if (!frame || !frame->getPlatformFrame()) return;
    if (HWND hwnd = static_cast<HWND>(frame->getPlatformFrame()->getPlatformRepresentation())) ::SetFocus(hwnd);
#else
    (void)frame;
#endif
}



}  // namespace

// ----------------------------------------------------------------------------------------- Model

int Model::listSize(int p)
{
    const auto& d = desc(p);
    switch (d.kind)
    {
        case desktop::Kind::Choice: return (int)d.choices.size();
        case desktop::Kind::Bool: return 2;
        case desktop::Kind::Int: return d.steps > 0 && d.steps < kMaxList ? d.steps + 1 : 0;
        case desktop::Kind::Float: return 0;
    }
    return 0;
}

int Model::index(int p, double v)
{
    const int n = std::max(listSize(p), 1);
    return std::clamp((int)std::lround(core().toPlain(p, (float)v) - desc(p).min), 0, n - 1);
}

double Model::valueOf(int p, int i) { return core().toNormalised(p, desc(p).min + (float)i); }

std::string Model::entry(int p, int i)
{
    const auto& d = desc(p);
    if (d.kind == desktop::Kind::Choice && i >= 0 && i < (int)d.choices.size()) return d.choices[(size_t)i];
    return textAt(p, valueOf(p, i));
}

double Model::snap(int p, double v)
{
    const int steps = desc(p).steps;
    return steps > 0 ? std::round(v * steps) / steps : v;
}

bool Model::shown(const When& w)
{
    if (w.param < 0) return true;
    return index(w.param, value(w.param)) == w.choice;
}

// ------------------------------------------------------------------------------------- helpers

void drawText(CDrawContext* c, const Style& s, const CRect& box, const std::string& text)
{
    if (text.empty()) return;
    const std::string t = s.upper ? upper(text) : text;
    c->setFont(s.font);
    c->setFontColor(s.colour);
    const double tw = c->getStringWidth(t.c_str());
    double x = box.left;
    if (s.align == Style::Align::Centre) x = box.left + (box.getWidth() - tw) / 2;
    else if (s.align == Style::Align::Right) x = box.right - tw;
    double top = box.top + (box.getHeight() - s.height) / 2;
    if (s.vertical == Style::Vertical::Top) top = box.top;
    else if (s.vertical == Style::Vertical::Bottom) top = box.bottom - s.height;
    c->drawString(t.c_str(), CPoint(x, top + s.ascent), true);
}

CColor withAlpha(CColor c, uint8_t alpha)
{
    c.alpha = alpha;
    return c;
}

double label(CDrawContext* c, CFontDesc* f, CColor colour, const std::string& t, const CRect& box, Align a)
{
    c->setFont(f);
    c->setFontColor(colour);
    const double w = c->getStringWidth(t.c_str());
    double x = box.left;
    if (a == Align::Centre) x = box.left + (box.getWidth() - w) / 2;
    else if (a == Align::Right) x = box.right - w;
    const auto pf = f->getPlatformFont();
    const double cap = pf ? pf->getCapHeight() : f->getSize() * 0.7;
    c->drawString(t.c_str(), CPoint(std::round(x), std::round(box.getCenter().y + cap / 2)), true);
    return w;
}

void roundBox(CDrawContext* c, const CRect& r, CColor fill, CColor frame, double radius)
{
    auto path = owned(c->createRoundRectGraphicsPath(r, radius));
    if (!path) return;
    c->setFillColor(fill);
    c->drawGraphicsPath(path, CDrawContext::kPathFilled);
    if (frame.alpha == 0) return;
    c->setFrameColor(frame);
    c->setLineWidth(1.5);
    c->drawGraphicsPath(path, CDrawContext::kPathStroked);
}

COptionMenu* newMenu()
{
    return new COptionMenu(CRect(), nullptr, -1, nullptr, nullptr,
                           COptionMenu::kPopupStyle | COptionMenu::kMultipleCheckStyle);
}

CMenuItem* addAction(COptionMenu* menu, const std::string& title, std::function<void()> fn, bool checked)
{
    auto* item = new CCommandMenuItem(CCommandMenuItem::Desc(title.c_str()));
    item->setActions([fn = std::move(fn)](CCommandMenuItem*) { fn(); });
    if (checked) item->setChecked(true);
    return menu->addEntry(item);
}

void popup(CFrame* frame, COptionMenu* menu, CPoint where, std::function<void()> closed)
{
    if (!frame || menu->getNbEntries() == 0)
    {
        menu->forget();
        return;
    }
    SharedPointer<CFrame> f = frame;
    frame->doAfterEventProcessing([f, menu, where, closed]() {
        menu->popup(f, where, [closed](COptionMenu*) {
            if (closed) closed();
        });
        menu->forget();
    });
}

// -------------------------------------------------------------------------------------- SlotView

SlotView::SlotView(Model& model, const Slot& slot) : CView(slot.rect), model_(model), slot_(slot)
{
    setWantsFocus(false);
}

SlotView::~SlotView()
{
    if (wheeling_) model_.end(slot_.param);
    if (typing_) typing_->unregisterTextEditListener(this);
}

CRect SlotView::at(const CRect& r) const
{
    CRect out = r;
    out.offset(getViewSize().left, getViewSize().top);
    return out;
}

bool SlotView::isList() const { return model_.listSize(slot_.param) > 0; }

void SlotView::refresh()
{
    if (wheeling_ && std::chrono::steady_clock::now() - lastWheel_ > kWheelRest) endWheel();
    const bool show = model_.shown(slot_.when);
    if (show != isVisible()) setVisible(show);
    const double v = model_.value(slot_.param);
    std::string t = slot_.note.empty() && slot_.kind != SlotKind::Radio ? model_.text(slot_.param) : std::string();
    if (v != shownValue_ || t != shownText_)
    {
        shownValue_ = v;
        shownText_ = std::move(t);
        invalid();
    }
}

void SlotView::draw(CDrawContext* c)
{
    const Layout& L = model_.layout;
    const SlotGeometry& g = L.slot;
    const int p = slot_.param;
    const double v = model_.value(p);
    shownValue_ = v;

    if (hover_ || dragging_ || typing_)
    {
        CRect f = at(g.focus);
        const bool active = dragging_ || typing_;
        CRect fill = f;
        fill.inset(4, 4);
        c->setFillColor(withAlpha(L.chrome.key, 0x12));
        c->drawRect(fill, kDrawFilled);
        c->setFrameColor(withAlpha(L.chrome.key, active ? 0xcc : 0x66));
        c->setLineWidth(2);
        f.inset(1, 1);
        c->drawRect(f, kDrawStroked);
    }

    const std::string name = model_.desc(p).name;
    switch (slot_.kind)
    {
        case SlotKind::Knob:
        case SlotKind::Menu:
            slot_.strip->draw(c, at(g.knob), slot_.strip->frameFor(v));
            break;
        case SlotKind::Toggle:
        case SlotKind::Press:
            (v >= 0.5 ? slot_.on : slot_.off)->draw(c, at(g.knob), 0);
            break;
        case SlotKind::Radio:
        {
            const int sel = model_.index(p, v);
            for (size_t i = 0; i < slot_.segments.size(); ++i)
            {
                const Segment& s = slot_.segments[i];
                (int)i == sel ? s.on->draw(c, at(CRect(s.x, g.radioY, s.x + s.w, g.radioY + g.radioH)), 0)
                              : s.off->draw(c, at(CRect(s.x, g.radioY, s.x + s.w, g.radioY + g.radioH)), 0);
            }
            drawText(c, L.styles.name, at(g.radioName), name);
            setDirty(false);
            return;
        }
    }
    drawText(c, L.styles.name, at(g.name), name);
    if (!slot_.note.empty())
        drawText(c, L.styles.note, at(g.value), slot_.note);
    else if (!typing_)
        drawText(c, L.styles.value, at(g.value), shownText_.empty() ? model_.text(p) : shownText_);
    setDirty(false);
}

int SlotView::segmentAt(const CPoint& where) const
{
    const SlotGeometry& g = model_.layout.slot;
    for (size_t i = 0; i < slot_.segments.size(); ++i)
    {
        const Segment& s = slot_.segments[i];
        if (at(CRect(s.x, g.radioY, s.x + s.w, g.radioY + g.radioH)).pointInside(where)) return (int)i;
    }
    return -1;
}

void SlotView::onMouseDownEvent(MouseDownEvent& e)
{
    const int p = slot_.param;
    // Control-click is the Mac's right click (VSTGUI reports Control as Super)
    if (e.buttonState.isRight() || (e.buttonState.isLeft() && e.modifiers.has(ModifierKey::Super)))
    {
        openContextMenu(e.mousePosition);
        e.consumed = true;
        return;
    }
    if (!e.buttonState.isLeft()) return;
    e.consumed = true;
    switch (slot_.kind)
    {
        case SlotKind::Radio:
        {
            const int i = segmentAt(e.mousePosition);
            if (i >= 0) model_.set(p, model_.valueOf(p, i));
            e.ignoreFollowUpMoveAndUpEvents(true);
            invalid();
            return;
        }
        case SlotKind::Toggle:
            model_.set(p, model_.value(p) >= 0.5 ? 0.0 : 1.0);
            e.ignoreFollowUpMoveAndUpEvents(true);
            invalid();
            return;
        case SlotKind::Press:
            model_.set(p, 1.0);   // the plugin acts on it and sets it back to Off
            e.ignoreFollowUpMoveAndUpEvents(true);
            invalid();
            return;
        case SlotKind::Knob:
        case SlotKind::Menu:
            break;
    }
    if ((e.clickCount == 2 && slot_.kind == SlotKind::Knob) || e.modifiers.has(ModifierKey::Alt))
    {
        model_.set(p, model_.desc(p).defNormalised);
        e.ignoreFollowUpMoveAndUpEvents(true);
        invalid();
        return;
    }
    pressed_ = true;
    dragging_ = false;
    travelled_ = 0.0;
    lastY_ = e.mousePosition.y;
    dragValue_ = model_.value(p);
}

void SlotView::onMouseMoveEvent(MouseMoveEvent& e)
{
    if (!pressed_) return;
    e.consumed = true;
    const int p = slot_.param;
    const double dy = lastY_ - e.mousePosition.y;
    lastY_ = e.mousePosition.y;
    travelled_ += std::abs(dy);
    if (!dragging_)
    {
        if (travelled_ < 3.0) return;
        dragging_ = true;
        model_.begin(p);
    }
    const double range = e.modifiers.has(ModifierKey::Shift) ? kDragRange * kFineFactor : kDragRange;
    dragValue_ = std::clamp(dragValue_ + dy / range, 0.0, 1.0);
    const double v = model_.snap(p, dragValue_);
    if (v != model_.value(p)) model_.perform(p, v);
    invalid();
}

void SlotView::onMouseUpEvent(MouseUpEvent& e)
{
    if (!pressed_) return;
    e.consumed = true;
    pressed_ = false;
    if (dragging_)
    {
        dragging_ = false;
        model_.end(slot_.param);
        invalid();
    }
    else if (slot_.kind == SlotKind::Menu && isList())
    {
        openList();
    }
}

void SlotView::onMouseCancelEvent(MouseCancelEvent& e)
{
    if (dragging_) model_.end(slot_.param);
    pressed_ = dragging_ = false;
    invalid();
    e.consumed = true;
}

void SlotView::onMouseEnterEvent(MouseEnterEvent& e)
{
    hover_ = true;
    invalid();
    e.consumed = true;
}

void SlotView::onMouseExitEvent(MouseExitEvent& e)
{
    hover_ = false;
    invalid();
    e.consumed = true;
}

void SlotView::onMouseWheelEvent(MouseWheelEvent& e)
{
    const int p = slot_.param;
    double d = e.deltaY;
    if (d == 0.0) return;
    e.consumed = true;
    if (!wheeling_)
    {
        wheeling_ = true;
        wheelSteps_ = 0.0;
        model_.begin(p);
    }
    lastWheel_ = std::chrono::steady_clock::now();
    const int n = model_.listSize(p);
    double v = model_.value(p);
    if (n > 1 || model_.desc(p).steps > 0)
    {
        // stepped: one step per notch, however finely the device reports
        wheelSteps_ += (e.flags & MouseWheelEvent::PreciseDeltas) ? d * 0.1 : d;
        const int steps = (int)wheelSteps_;
        if (steps == 0) return;
        wheelSteps_ -= steps;
        const int count = n > 1 ? n - 1 : model_.desc(p).steps;
        v = std::clamp(std::round(v * count + steps) / count, 0.0, 1.0);
    }
    else
    {
        const double step = e.modifiers.has(ModifierKey::Shift) ? kWheelStep / kFineFactor : kWheelStep;
        v = std::clamp(v + d * step, 0.0, 1.0);
    }
    model_.perform(p, v);
    invalid();
}

void SlotView::endWheel()
{
    wheeling_ = false;
    model_.end(slot_.param);
}

void SlotView::openList()
{
    const int p = slot_.param;
    const int n = model_.listSize(p);
    const int current = model_.index(p, model_.value(p));
    COptionMenu* menu = newMenu();
    for (int i = 0; i < n; ++i)
        addAction(menu, model_.entry(p, i), [this, p, i]() { model_.set(p, model_.valueOf(p, i)); invalid(); },
                  i == current);
    CPoint where(at(model_.layout.slot.knob).left, at(model_.layout.slot.knob).bottom);
    localToFrame(where);
    popup(getFrame(), menu, where);
}

void SlotView::openContextMenu(const CPoint& at_)
{
    const int p = slot_.param;
    COptionMenu* menu = newMenu();
    CMenuItem* title = menu->addEntry(model_.desc(p).name.c_str());
    title->setIsTitle(true);
    const int n = model_.listSize(p);
    if (n > 0 && slot_.kind != SlotKind::Press)
    {
        const int current = model_.index(p, model_.value(p));
        for (int i = 0; i < n; ++i)
            addAction(menu, model_.entry(p, i), [this, p, i]() { model_.set(p, model_.valueOf(p, i)); invalid(); },
                      i == current);
        menu->addSeparator();
    }
    addAction(menu, "Default value", [this, p]() { model_.set(p, model_.desc(p).defNormalised); invalid(); });
    auto type = std::make_shared<bool>(false);
    if (slot_.kind == SlotKind::Knob && slot_.note.empty())
        addAction(menu, "Type a value...", [type]() { *type = true; });
    CPoint where(at_);
    localToFrame(where);
    SharedPointer<SlotView> self(this);
    popup(getFrame(), menu, where, [self, type]() {
        if (*type) self->startTyping();
    });
}

void SlotView::startTyping()
{
    auto* parent = getParentView() ? getParentView()->asViewContainer() : nullptr;
    if (!parent || typing_) return;
    const Layout& L = model_.layout;
    const CRect r = at(L.slot.value);
    auto* edit = new CTextEdit(r, this, -1, model_.text(slot_.param).c_str());
    edit->setFont(L.styles.value.font);
    edit->setFontColor(L.chrome.value);
    edit->setBackColor(withAlpha(L.chrome.bottom, 0xee));
    edit->setFrameColor(withAlpha(L.chrome.key, 0xcc));
    edit->setHoriAlign(kLeftText);
    edit->setStyle(CParamDisplay::kRoundRectStyle);
    edit->setRoundRectRadius(6);
    edit->registerTextEditListener(this);
    typing_ = edit;
    parent->addView(edit);
    if (auto* frame = getFrame())
    {
        takeKeyboard(frame);
        frame->setFocusView(edit);
    }
    invalid();
}

void SlotView::valueChanged(CControl* control)
{
    if (control != typing_) return;
    float n = 0.0f;
    if (model_.core().parse(slot_.param, typing_->getText().getString(), n)) model_.set(slot_.param, n);
    invalid();
}

// Return, Escape or a click elsewhere. valueChanged has had the text if it changed; a field left
// unchanged reports nothing else, so this is where the field closes.
void SlotView::onTextEditPlatformControlLostFocus(CTextEdit* edit)
{
    if (edit != typing_) return;
    typing_ = nullptr;
    edit->unregisterTextEditListener(this);
    SharedPointer<CTextEdit> keep = edit;
    Call::later([keep]() {
        if (auto* parent = keep->getParentView()) parent->asViewContainer()->removeView(keep);
    });
    invalid();
}

// ----------------------------------------------------------------------------------- DormantView

DormantView::DormantView(Model& model, const Slot& slot) : CView(slot.rect), model_(model), slot_(slot)
{
    setMouseEnabled(false);
}

void DormantView::refresh()
{
    const bool show = !model_.shown(slot_.when);
    if (show != isVisible()) setVisible(show);
}

void DormantView::draw(CDrawContext* c)
{
    const Layout& L = model_.layout;
    auto at = [this](CRect r) {
        r.offset(getViewSize().left, getViewSize().top);
        return r;
    };
    slot_.seat->draw(c, at(L.slot.knob), 0);
    drawText(c, L.styles.dormantName, at(L.slot.name), model_.desc(slot_.param).name);
    drawText(c, L.styles.dormantNote, at(L.slot.value), slot_.dormant);
    setDirty(false);
}

// --------------------------------------------------------------------------------------- VizView

VizView::VizView(Model& model, const Viz& viz) : CView(viz.rect), model_(model), viz_(viz)
{
    setMouseEnabled(false);
}

void VizView::refresh()
{
    const bool show = model_.shown(viz_.when);
    if (show != isVisible()) setVisible(show);
    const int f = viz_.param >= 0 ? viz_.image->frameFor(model_.value(viz_.param)) : 0;
    if (f != frame_)
    {
        frame_ = f;
        invalid();
    }
}

void VizView::draw(CDrawContext* c)
{
    if (frame_ < 0) frame_ = viz_.param >= 0 ? viz_.image->frameFor(model_.value(viz_.param)) : 0;
    viz_.image->draw(c, getViewSize(), frame_);
    setDirty(false);
}

// ----------------------------------------------------------------------------------- ReadoutView

ReadoutView::ReadoutView(Model& model, const Readout& r) : CView(r.rect), model_(model), readout_(r)
{
    setMouseEnabled(false);
}

void ReadoutView::refresh()
{
    const bool show = model_.shown(readout_.when);
    if (show != isVisible()) setVisible(show);
    std::string t = model_.text(readout_.param);
    if (t != shown_)
    {
        shown_ = std::move(t);
        invalid();
    }
}

void ReadoutView::draw(CDrawContext* c)
{
    if (shown_.empty()) shown_ = model_.text(readout_.param);
    drawText(c, readout_.style, getViewSize(), shown_);
    setDirty(false);
}

// ------------------------------------------------------------------------------------ MarkerView

MarkerView::MarkerView(Model& model, const Markers& markers) : CView(markers.rect), model_(model), m_(markers)
{
    font_ = makeOwned<CFontDesc>(model_.layout.chrome.uiFont.c_str(), 16);
    shown_.assign(m_.params.size(), -1.0);
}

double MarkerView::xOf(int i) const
{
    return m_.x0 + model_.value(m_.params[(size_t)i]) * (m_.x1 - m_.x0);
}

double MarkerView::valueAt(double x) const { return std::clamp((x - m_.x0) / (m_.x1 - m_.x0), 0.0, 1.0); }

int MarkerView::nearest(const CPoint& p) const
{
    const bool under = p.y > getViewSize().bottom - 24;   // the row the loop points sit in
    int best = -1;
    double bestD = 1e9;
    for (size_t i = 0; i < m_.params.size(); ++i)
    {
        const double d = std::abs(p.x - xOf((int)i)) + (m_.loop[i] == under ? 0.0 : 4.0);
        if (d < bestD)
        {
            bestD = d;
            best = (int)i;
        }
    }
    return best;
}

void MarkerView::refresh()
{
    bool changed = false;
    for (size_t i = 0; i < m_.params.size(); ++i)
    {
        const double v = model_.value(m_.params[i]);
        changed = changed || v != shown_[i];
        shown_[i] = v;
    }
    if (changed && (hot_ >= 0 || dragging_ >= 0)) invalid();
}

void MarkerView::draw(CDrawContext* c)
{
    const int i = dragging_ >= 0 ? dragging_ : hot_;
    if (i < 0)
    {
        setDirty(false);
        return;
    }
    const Chrome& ch = model_.layout.chrome;
    const CRect v = getViewSize();
    const double x = std::round(xOf(i)) + 0.5;
    c->setFrameColor(withAlpha(ch.key, dragging_ >= 0 ? 0xee : 0x99));
    c->setLineWidth(2);
    c->drawLine(CPoint(x, v.top), CPoint(x, v.bottom));
    const int p = m_.params[(size_t)i];
    std::string t = model_.desc(p).name + "  " + model_.text(p);
    for (char& ch_ : t)
        if ((unsigned char)ch_ < 0x80) ch_ = (char)std::toupper((unsigned char)ch_);
    c->setFont(font_);
    const double w = c->getStringWidth(t.c_str()) + 20;
    const double left = std::clamp(x + 8, v.left, v.right - w);
    const CRect box(left, v.top + 4, left + w, v.top + 30);
    roundBox(c, box, withAlpha(ch.bottom, 0xe8), withAlpha(ch.key, 0xaa), 7);
    label(c, font_, ch.value, t, box, Align::Centre);
    setDirty(false);
}

void MarkerView::onMouseDownEvent(MouseDownEvent& e)
{
    if (!e.buttonState.isLeft()) return;
    e.consumed = true;
    dragging_ = nearest(e.mousePosition);
    if (dragging_ < 0) return;
    const int p = m_.params[(size_t)dragging_];
    model_.begin(p);
    model_.perform(p, valueAt(e.mousePosition.x));
    invalid();
}

void MarkerView::onMouseMoveEvent(MouseMoveEvent& e)
{
    if (dragging_ >= 0)
    {
        e.consumed = true;
        model_.perform(m_.params[(size_t)dragging_], valueAt(e.mousePosition.x));
        invalid();
        return;
    }
    const int i = nearest(e.mousePosition);
    if (i != hot_)
    {
        hot_ = i;
        invalid();
    }
}

void MarkerView::onMouseUpEvent(MouseUpEvent& e)
{
    if (dragging_ < 0) return;
    e.consumed = true;
    model_.end(m_.params[(size_t)dragging_]);
    dragging_ = -1;
    invalid();
}

void MarkerView::onMouseCancelEvent(MouseCancelEvent& e)
{
    if (dragging_ >= 0) model_.end(m_.params[(size_t)dragging_]);
    dragging_ = -1;
    invalid();
    e.consumed = true;
}

void MarkerView::onMouseExitEvent(MouseExitEvent& e)
{
    hot_ = -1;
    invalid();
    e.consumed = true;
}

// -------------------------------------------------------------------------------------- PageView

PageView::PageView(Model& model, const Page& page, const CRect& rect, Folder* folder, std::function<void()> dropped)
: CViewContainer(rect), model_(model)
{
    setBackgroundColor(model.layout.chrome.bottom);
    setBackground(page.bg->bitmap);
    for (const Header& h : page.headers) addView(new ImageView(*h.image, h.rect));
    auto add = [this](CView* v, Live* live) {
        addView(v);
        live_.push_back(live);
    };
    for (const Viz& z : page.viz)
    {
        if (z.param >= 0 && z.param >= model.core().numParams()) continue;
        auto* v = new VizView(model, z);
        add(v, v);
    }
    for (const Readout& r : page.readouts)
    {
        if (!model.exists(r.param)) continue;
        auto* v = new ReadoutView(model, r);
        add(v, v);
    }
    for (const Slot& s : page.slots)
    {
        if (!model.exists(s.param) || s.dormant.empty()) continue;
        auto* v = new DormantView(model, s);
        add(v, v);
    }
    if (page.markers.present)
    {
        bool all = true;
        for (int p : page.markers.params) all = all && model.exists(p);
        if (all)
        {
            auto* v = new MarkerView(model, page.markers);
            add(v, v);
        }
    }
    if (folder && page.files.present)
    {
        auto* list = new FileList(model, *folder, page.files.list);
        add(list, list);
        auto* buttons = new FileButtons(model, *folder, page.files.panel);
        add(buttons, buttons);
    }
    for (const Slot& s : page.slots)
    {
        if (!model.exists(s.param)) continue;
        auto* v = new SlotView(model, s);
        add(v, v);
    }
    if (folder)
    {
        dropFont_ = makeOwned<CFontDesc>(model.layout.chrome.uiFont.c_str(), 30);
        dropText_ = "DROP TO LOAD THE " + folder->noun();
        setDropTarget(makeOwned<FileDrop>(
            *folder,
            [this](bool hover) {
                dropHover_ = hover;
                invalid();
            },
            std::move(dropped)));
    }
    refresh();
}

void PageView::refresh()
{
    for (Live* l : live_) l->refresh();
}

void PageView::drawRect(CDrawContext* c, const CRect& update)
{
    CViewContainer::drawRect(c, update);
    if (!dropHover_) return;
    const Chrome& ch = model_.layout.chrome;
    CRect r = getViewSize();
    r.inset(10, 10);
    roundBox(c, r, withAlpha(ch.key, 0x22), withAlpha(ch.key, 0xdd), 18);
    label(c, dropFont_, ch.value, dropText_, r, Align::Centre);
}

}  // namespace peacock::editor
