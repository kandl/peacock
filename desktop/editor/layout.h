// layout.h - the editor's page model, read from Resources/UI/layout.json (docs/VST3.md, "The editor").
//
// SPDX-License-Identifier: MIT
//
// ui/peacock_desktop.py writes layout.json and its images from the same page model and plan() the
// MPC skin is built from, so the desktop pages are the MPC's pages: the same slots, art and text
// styles, in the MPC's page coordinates (1280 x 628). Everything is parsed and checked here, once;
// the views trust what they get.

#ifndef PEACOCK_EDITOR_LAYOUT_H
#define PEACOCK_EDITOR_LAYOUT_H

#include "vstgui/lib/cbitmap.h"
#include "vstgui/lib/ccolor.h"
#include "vstgui/lib/cfont.h"
#include "vstgui/lib/crect.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace peacock::editor {

using VSTGUI::CColor;
using VSTGUI::CPoint;
using VSTGUI::CRect;

// An MPC Label style. height is JUCE's (ascent + descent); em and ascent are what that means for the
// face, so text sits where the MPC draws it.
struct Style
{
    VSTGUI::SharedPointer<VSTGUI::CFontDesc> font;
    double height = 0, ascent = 0;
    CColor colour;
    enum class Align { Left, Centre, Right } align = Align::Left;
    enum class Vertical { Top, Middle, Bottom } vertical = Vertical::Middle;
    bool upper = false;
};

// One PNG: a vertical strip of frames, each w x h page units (the file may be drawn at 2x).
struct Image
{
    VSTGUI::SharedPointer<VSTGUI::CBitmap> bitmap;   // the whole file; null when it is held as tiles
    // A strip taller than the platform draws (Direct2D: 16384 px a side) is held as tiles of whole
    // frames, framesPerTile frames each.
    std::vector<VSTGUI::SharedPointer<VSTGUI::CBitmap>> tiles;
    int framesPerTile = 0;
    double frameH = 0;   // a frame's height in the file, in points
    int frames = 1;
    double w = 0, h = 0;
    void draw(VSTGUI::CDrawContext* context, const CRect& where, int frame, float alpha = 1.0f) const;
    // the frame that shows a normalised value: frame k was drawn for k / (frames - 1)
    int frameFor(double normalised) const;
};

// Shown only while parameter `param` is at choice `choice` of `choices`; param < 0: always.
struct When
{
    int param = -1, choice = 0, choices = 2;
};

enum class SlotKind { Knob, Menu, Toggle, Press, Radio };

struct Segment
{
    double x = 0, w = 0;
    const Image* on = nullptr;
    const Image* off = nullptr;
};

// One control cell of a page (262 x 141): its art, name, value or note, and its dormant face.
struct Slot
{
    int param = 0;
    SlotKind kind = SlotKind::Knob;
    bool bipolar = false;
    CRect rect;
    std::string note, dormant;
    When when;
    const Image* strip = nullptr;   // Knob, Menu
    const Image* on = nullptr;      // Toggle, Press
    const Image* off = nullptr;
    const Image* seat = nullptr;    // the dormant knob seat, with `dormant`
    std::vector<Segment> segments;  // Radio
};

struct Viz
{
    const Image* image = nullptr;
    CRect rect;
    int param = -1;                 // < 0: a still image
    When when;
};

struct Readout
{
    int param = 0;
    CRect rect;
    Style style;
    When when;
};

struct Header
{
    const Image* image = nullptr;
    CRect rect;
};

// Where a page that plays a sample file puts the desktop's file browser (Plume's SAMPLE page): the
// folder list over the MPC browser's rows, the Load and Prev/Next buttons over its three controls.
struct FilesArea
{
    bool present = false;
    CRect list, panel;
};

// Region marks under a waveform (Plume's Start, End and loop), dragged along it with the mouse. A
// mark at value v sits at x0 + v * (x1 - x0).
struct Markers
{
    bool present = false;
    CRect rect;
    double x0 = 0, x1 = 1;
    std::vector<int> params;
    std::vector<bool> loop;   // a loop point (drawn under the waveform) rather than a region end
};

struct Page
{
    std::string name;
    const Image* bg = nullptr;
    FilesArea files;
    Markers markers;
    std::vector<Header> headers;
    std::vector<Viz> viz;
    std::vector<Readout> readouts;
    std::vector<Slot> slots;
};

struct SlotGeometry
{
    CRect focus, knob, name, value, radioName;   // inside a slot
    double radioY = 0, radioH = 0;
};

struct Styles
{
    Style name, value, note, dormantName, dormantNote;
};

struct Chrome
{
    CColor top, bottom, name, value, caption, key;
    std::vector<CColor> ramp;
    std::string titleFont, uiFont, uiRegularFont, uiLightFont;
};

struct Layout
{
    std::string name, tagline, spec;
    CPoint page;
    SlotGeometry slot;
    Styles styles;
    Chrome chrome;
    std::map<std::string, Image> images;   // pages point into it
    std::vector<Page> pages;
    int dicePress = -1, diceMode = -1;
};

// Reads folder/layout.json and every image it names. nullptr and a message if anything is missing
// or malformed.
std::unique_ptr<Layout> loadLayout(const std::string& folder, std::string& error);

CColor parseColour(const std::string& aarrggbb);

}  // namespace peacock::editor

#endif
