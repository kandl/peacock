// controls.h - the editor's views of one page: slots, viz, readouts (docs/VST3.md, "The editor").
//
// SPDX-License-Identifier: MIT
//
// Every view reads parameter values from the controller (Adapter::getParamNormalized) and edits
// through Model, which turns a gesture into the controller's begin/perform/end. Views never cache
// what they show beyond the last drawn value: Editor's timer calls refresh() on every live view,
// and a view redraws only when its value, text or visibility changed.

#ifndef PEACOCK_EDITOR_CONTROLS_H
#define PEACOCK_EDITOR_CONTROLS_H

#include "layout.h"

#include "adapter.h"

#include "vstgui/lib/controls/icontrollistener.h"
#include "vstgui/lib/controls/itexteditlistener.h"
#include "vstgui/lib/cview.h"
#include "vstgui/lib/cviewcontainer.h"

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace VSTGUI {
class COptionMenu;
class CTextEdit;
}  // namespace VSTGUI

namespace peacock::editor {

using namespace VSTGUI;

// What the views know of the plugin: values, text, choices, and edit gestures.
class Model
{
public:
    Model(vst3::Adapter& adapter, const Layout& layout) : adapter(adapter), layout(layout) {}

    vst3::Adapter& adapter;
    const Layout& layout;

    desktop::Core& core() { return adapter.core(); }
    const desktop::ParamDesc& desc(int p) { return core().param(p); }
    bool exists(int p) { return p >= 0 && p < core().numParams() && !adapter.isHidden(p); }
    double value(int p) const { return adapter.getParamNormalized((Steinberg::Vst::ParamID)p); }
    std::string text(int p) { return textAt(p, value(p)); }
    std::string textAt(int p, double v) { return core().text(p, (float)v); }

    // a stepped parameter as a list: Choice and Bool always, Int up to kMaxList values; 0 otherwise
    static constexpr int kMaxList = 64;
    int listSize(int p);
    int index(int p, double v);           // the list entry of a value
    double valueOf(int p, int index);     // the value of a list entry
    std::string entry(int p, int index);  // its text
    double snap(int p, double v);         // a stepped parameter's nearest step

    bool shown(const When& w);

    void begin(int p) { adapter.editBegin((Steinberg::Vst::ParamID)p); }
    void perform(int p, double v) { adapter.editPerform((Steinberg::Vst::ParamID)p, v); }
    void end(int p) { adapter.editEnd((Steinberg::Vst::ParamID)p); }
    void set(int p, double v)
    {
        begin(p);
        perform(p, v);
        end(p);
    }
};

// Draws text the way an MPC Label does: style's em size, ascent and justification inside box.
void drawText(CDrawContext* context, const Style& style, const CRect& box, const std::string& text);

// The editor's own drawing: text centred on its capitals in box (returns its width), a rounded box.
enum class Align { Left, Centre, Right };
double label(CDrawContext* c, CFontDesc* font, CColor colour, const std::string& text, const CRect& box, Align a);
void roundBox(CDrawContext* c, const CRect& r, CColor fill, CColor frame, double radius = 8.0);
CColor withAlpha(CColor c, uint8_t alpha);
// Builds a menu item that runs fn when chosen.
CMenuItem* addAction(COptionMenu* menu, const std::string& title, std::function<void()> fn, bool checked = false);
// Shows menu (one reference, released after) at a point in frame coordinates, after the current event.
// closed runs once the menu has gone and VSTGUI has handed the focus back to the view that had it
// before. An item that opens a text field must leave the field to closed, or it loses the focus at once.
void popup(CFrame* frame, COptionMenu* menu, CPoint where, std::function<void()> closed = {});
COptionMenu* newMenu();

struct Live
{
    virtual ~Live() = default;
    virtual void refresh() = 0;
};

class SlotView : public CView, public Live, public IControlListener, public VSTGUI::TextEditListenerAdapter
{
public:
    SlotView(Model& model, const Slot& slot);
    ~SlotView() override;

    void refresh() override;
    void draw(CDrawContext* context) override;
    void onMouseDownEvent(MouseDownEvent& event) override;
    void onMouseMoveEvent(MouseMoveEvent& event) override;
    void onMouseUpEvent(MouseUpEvent& event) override;
    void onMouseCancelEvent(MouseCancelEvent& event) override;
    void onMouseEnterEvent(MouseEnterEvent& event) override;
    void onMouseExitEvent(MouseExitEvent& event) override;
    void onMouseWheelEvent(MouseWheelEvent& event) override;
    void valueChanged(CControl* control) override;
    void onTextEditPlatformControlLostFocus(CTextEdit* edit) override;

private:
    CRect at(const CRect& inSlot) const;
    bool isList() const;
    int segmentAt(const CPoint& where) const;
    void openList();
    void openContextMenu(const CPoint& where);
    void startTyping();
    void endWheel();

    Model& model_;
    const Slot& slot_;
    double shownValue_ = -1.0;
    std::string shownText_;
    bool hover_ = false;
    // a drag: the gesture opens on the first move, so a click alone edits nothing
    bool pressed_ = false, dragging_ = false;
    double lastY_ = 0.0, dragValue_ = 0.0, travelled_ = 0.0;
    // the wheel: one gesture until it rests for kWheelRest
    bool wheeling_ = false;
    double wheelSteps_ = 0.0;
    std::chrono::steady_clock::time_point lastWheel_;
    CTextEdit* typing_ = nullptr;
};

// The knob seat and the note a control shows while its condition is off ("synced to tempo").
class DormantView : public CView, public Live
{
public:
    DormantView(Model& model, const Slot& slot);
    void refresh() override;
    void draw(CDrawContext* context) override;

private:
    Model& model_;
    const Slot& slot_;
};

class VizView : public CView, public Live
{
public:
    VizView(Model& model, const Viz& viz);
    void refresh() override;
    void draw(CDrawContext* context) override;

private:
    Model& model_;
    const Viz& viz_;
    int frame_ = -1;
};

class ReadoutView : public CView, public Live
{
public:
    ReadoutView(Model& model, const Readout& readout);
    void refresh() override;
    void draw(CDrawContext* context) override;

private:
    Model& model_;
    const Readout& readout_;
    std::string shown_;
};

// Region marks dragged along a waveform. A press takes the nearest mark (over the waveform a region
// end wins a tie, under it a loop point) and moves it to the mouse; hovering shows which and where.
class MarkerView : public CView, public Live
{
public:
    MarkerView(Model& model, const Markers& markers);
    void refresh() override;
    void draw(CDrawContext* c) override;
    void onMouseDownEvent(MouseDownEvent& e) override;
    void onMouseMoveEvent(MouseMoveEvent& e) override;
    void onMouseUpEvent(MouseUpEvent& e) override;
    void onMouseCancelEvent(MouseCancelEvent& e) override;
    void onMouseExitEvent(MouseExitEvent& e) override;

private:
    int nearest(const CPoint& p) const;
    double xOf(int i) const;
    double valueAt(double x) const;

    Model& model_;
    const Markers& m_;
    int hot_ = -1, dragging_ = -1;
    std::vector<double> shown_;
    SharedPointer<CFontDesc> font_;
};

class ImageView : public CView
{
public:
    ImageView(const Image& image, const CRect& rect) : CView(rect), image_(image) {}
    void draw(CDrawContext* context) override { image_.draw(context, getViewSize(), 0); setDirty(false); }

private:
    const Image& image_;
};

class Folder;

// One page in the MPC's page coordinates, its background and every view on it. With a folder (the
// plugin plays sample files), a WAV dropped on the page loads, and a page with a files area shows
// the desktop's file browser there.
class PageView : public CViewContainer
{
public:
    PageView(Model& model, const Page& page, const CRect& rect, Folder* folder, std::function<void()> dropped);
    void refresh();
    void drawRect(CDrawContext* c, const CRect& update) override;

private:
    Model& model_;
    std::vector<Live*> live_;
    bool dropHover_ = false;
    std::string dropText_;
    SharedPointer<CFontDesc> dropFont_;
};

}  // namespace peacock::editor

#endif
