// files.cpp - the desktop's way to a sample file (files.h).
//
// SPDX-License-Identifier: MIT

#include "files.h"

#include "../../shared/peacock/desktop.h"
#include "../../shared/peacock/fs.h"

#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cfileselector.h"
#include "vstgui/lib/cframe.h"
#include "vstgui/lib/events.h"
#include "vstgui/lib/idatapackage.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace peacock::editor {

namespace {

constexpr size_t kMaxEntries = 4096;
constexpr double kHeadH = 34.0;
constexpr double kRowH = 32.0;

// The top of the folder tree: "/", or on Windows "" for the list of drives.
#if defined(_WIN32)
const std::string kTop;
#else
const std::string kTop = "/";
#endif

bool isWav(const std::string& name)
{
    if (name.size() < 5) return false;
    std::string ext = name.substr(name.size() - 4);
    for (char& ch : ext) ch = (char)std::tolower((unsigned char)ch);
    return ext == ".wav";
}

std::string parentOf(std::string p)
{
    p = fs::normalise(p);
    const size_t slash = p.rfind('/');
    if (slash == std::string::npos) return kTop;   // "C:" on Windows: the drives
    return slash == 0 ? std::string("/") : p.substr(0, slash);
}

std::string homeFolder()
{
#if defined(_WIN32)
    const wchar_t* home = _wgetenv(L"USERPROFILE");
    return home && home[0] ? fs::normalise(fs::narrow(home)) : std::string("C:");
#else
    const char* home = std::getenv("HOME");
    return home && home[0] ? std::string(home) : std::string("/");
#endif
}

bool lessNoCase(const std::string& a, const std::string& b)
{
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
    {
        const int x = std::tolower((unsigned char)a[i]), y = std::tolower((unsigned char)b[i]);
        if (x != y) return x < y;
    }
    return a.size() < b.size();
}

std::string withoutWav(const std::string& name) { return isWav(name) ? name.substr(0, name.size() - 4) : name; }

// text cut to width, its end replaced by "..." (tail = false) or its start (tail = true)
std::string fit(CDrawContext* c, CFontDesc* f, std::string t, double width, bool tail)
{
    c->setFont(f);
    if (c->getStringWidth(t.c_str()) <= width) return t;
    while (!t.empty())
    {
        if (tail)
        {
            size_t cut = 1;
            while (cut < t.size() && ((unsigned char)t[cut] & 0xC0) == 0x80) ++cut;
            t.erase(0, cut);
        }
        else
        {
            t.pop_back();
            while (!t.empty() && ((unsigned char)t.back() & 0xC0) == 0x80) t.pop_back();
        }
        const std::string s = tail ? "..." + t : t + "...";
        if (c->getStringWidth(s.c_str()) <= width) return s;
    }
    return "...";
}

}  // namespace

// ---------------------------------------------------------------------------------------- Folder

void Folder::start()
{
    playing_ = hooks_.currentFile();
    if (!playing_.empty() && list(parentOf(playing_))) return;
    const std::string h = homeFolder();
    if (list(h + "/Music")) return;
    list(h);
}

bool Folder::list(const std::string& dir)
{
    std::vector<Entry> dirs, wavs;
    std::vector<fs::Item> items;
    bool drives = false;
#if defined(_WIN32)
    drives = dir == kTop;
    if (drives)
        for (const std::string& d : fs::drives()) dirs.push_back({Entry::Kind::Dir, d, d});
#endif
    if (!drives && !fs::list(dir, items)) return false;
    for (const fs::Item& it : items)
    {
        const std::string path = dir == "/" ? "/" + it.name : dir + "/" + it.name;
        if (it.file && isWav(it.name)) wavs.push_back({Entry::Kind::Wav, it.name, path});
        else if (it.folder) dirs.push_back({Entry::Kind::Dir, it.name, path});
        if (dirs.size() + wavs.size() >= kMaxEntries) break;
    }
    auto byName = [](const Entry& a, const Entry& b) { return lessNoCase(a.name, b.name); };
    std::sort(dirs.begin(), dirs.end(), byName);
    std::sort(wavs.begin(), wavs.end(), byName);
    entries_.clear();
    if (dir != kTop) entries_.push_back({Entry::Kind::Up, "..", parentOf(dir)});
    entries_.insert(entries_.end(), dirs.begin(), dirs.end());
    entries_.insert(entries_.end(), wavs.begin(), wavs.end());
    dir_ = dir;
    return true;
}

bool Folder::follow()
{
    const std::string f = hooks_.currentFile();
    if (f == playing_) return false;
    playing_ = f;
    if (!f.empty() && parentOf(f) != dir_) list(parentOf(f));
    return true;
}

int Folder::indexOf(const std::string& path) const
{
    for (size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].path == path) return (int)i;
    return -1;
}

void Folder::open(const Entry& e)
{
    if (e.kind == Entry::Kind::Wav) load(e.path);
    else list(e.path);
}

void Folder::step(int by)
{
    std::vector<int> wavs;
    for (size_t i = 0; i < entries_.size(); ++i)
        if (entries_[i].kind == Entry::Kind::Wav) wavs.push_back((int)i);
    if (wavs.empty()) return;
    const int n = (int)wavs.size();
    int at = -1;
    for (int k = 0; k < n; ++k)
        if (entries_[(size_t)wavs[(size_t)k]].path == playing_) at = k;
    const int next = at < 0 ? (by > 0 ? 0 : n - 1) : ((at + by) % n + n) % n;
    load(entries_[(size_t)wavs[(size_t)next]].path);
}

void Folder::load(const std::string& path) { hooks_.loadFile(path); }

std::string Folder::status() { return hooks_.fileStatus(); }

std::string Folder::noun() const
{
    std::string s = hooks_.fileNoun();
    for (char& ch : s) ch = (char)std::toupper((unsigned char)ch);
    return s;
}

// -------------------------------------------------------------------------------------- FileList

FileList::FileList(Model& model, Folder& folder, const CRect& rect) : CView(rect), model_(model), folder_(folder)
{
    const Chrome& ch = model_.layout.chrome;
    head_ = makeOwned<CFontDesc>(ch.uiFont.c_str(), 15);
    row_ = makeOwned<CFontDesc>(ch.uiRegularFont.c_str(), 17);
    rowBold_ = makeOwned<CFontDesc>(ch.uiFont.c_str(), 18);
    reveal(folder_.indexOf(folder_.playing()));
}

int FileList::visibleRows() const { return std::max(1, (int)((getViewSize().getHeight() - kHeadH - 8) / kRowH)); }

int FileList::rowAt(const CPoint& p) const
{
    const CRect v = getViewSize();
    if (!v.pointInside(p) || p.y < v.top + kHeadH + 4) return -1;
    const int r = (int)((p.y - v.top - kHeadH - 4) / kRowH);
    const int i = top_ + r;
    return r < visibleRows() && i < (int)folder_.entries().size() ? i : -1;
}

void FileList::reveal(int index)
{
    const int n = (int)folder_.entries().size(), rows = visibleRows();
    if (index >= 0)
    {
        if (index < top_) top_ = index;
        else if (index >= top_ + rows) top_ = index - rows + 1;
    }
    top_ = std::clamp(top_, 0, std::max(0, n - rows));
}

void FileList::refresh()
{
    if (folder_.follow())
    {
        reveal(folder_.indexOf(folder_.playing()));
        invalid();
    }
    if (folder_.dir() != shownDir_ || folder_.playing() != shownPlaying_) invalid();
}

void FileList::draw(CDrawContext* c)
{
    const Chrome& ch = model_.layout.chrome;
    const CRect v = getViewSize();
    shownDir_ = folder_.dir();
    shownPlaying_ = folder_.playing();

    // over the MPC browser's rows, whose art has a cursor bar in the middle
    roundBox(c, v, withAlpha(ch.bottom, 0xf4), withAlpha(ch.key, 0x38), 14);
    const CRect head(v.left + 18, v.top + 2, v.right - 18, v.top + kHeadH);
    label(c, head_, ch.caption, fit(c, head_, shownDir_ == kTop && kTop.empty() ? "Drives" : shownDir_, head.getWidth(), true),
          head, Align::Left);
    c->setFrameColor(withAlpha(ch.key, 0x30));
    c->setLineWidth(1);
    c->drawLine(CPoint(v.left + 12, v.top + kHeadH + 0.5), CPoint(v.right - 12, v.top + kHeadH + 0.5));

    const auto& entries = folder_.entries();
    const int rows = visibleRows();
    if (entries.size() <= (shownDir_ == kTop ? 0u : 1u))   // nothing below the Up row (the top has none)
        label(c, row_, ch.caption, "no WAVs here", CRect(v.left + 18, v.top + kHeadH + 4, v.right - 18,
                                                          v.top + kHeadH + 4 + kRowH * (entries.empty() ? 1 : 3)),
              Align::Centre);
    for (int r = 0; r < rows; ++r)
    {
        const int i = top_ + r;
        if (i >= (int)entries.size()) break;
        const Folder::Entry& e = entries[(size_t)i];
        const CRect rr(v.left + 8, v.top + kHeadH + 4 + r * kRowH, v.right - 20, v.top + kHeadH + 4 + (r + 1) * kRowH);
        const bool playing = e.kind == Folder::Entry::Kind::Wav && e.path == shownPlaying_;
        if (playing) roundBox(c, rr, withAlpha(ch.key, 0x2e), withAlpha(ch.key, 0xa0), 8);
        else if (i == hot_) roundBox(c, rr, CColor(255, 255, 255, 0x10), CColor(255, 255, 255, 0x00), 8);

        // the kind, as a small glyph
        const CPoint g(rr.left + 18, rr.getCenter().y);
        switch (e.kind)
        {
            case Folder::Entry::Kind::Up:
            {
                CDrawContext::PointList pts = {CPoint(g.x - 6, g.y + 4), CPoint(g.x + 6, g.y + 4), CPoint(g.x, g.y - 5)};
                c->setFillColor(ch.caption);
                c->drawPolygon(pts, kDrawFilled);
                break;
            }
            case Folder::Entry::Kind::Dir:
                roundBox(c, CRect(g.x - 8, g.y - 6, g.x + 8, g.y + 6), withAlpha(ch.name, 0x50), withAlpha(ch.name, 0xa0), 3);
                break;
            case Folder::Entry::Kind::Wav:
                c->setFillColor(playing ? ch.key : withAlpha(ch.key, 0x99));
                for (int k = 0; k < 4; ++k)
                {
                    const double h = (k == 1 || k == 2) ? 12.0 : 6.0;
                    c->drawRect(CRect(g.x - 7 + k * 4, g.y - h / 2, g.x - 5 + k * 4, g.y + h / 2), kDrawFilled);
                }
                break;
        }
        const CRect tr(rr.left + 38, rr.top, rr.right - 10, rr.bottom);
        const std::string name = e.kind == Folder::Entry::Kind::Up ? "parent folder" : withoutWav(e.name);
        CFontDesc* f = playing ? rowBold_.get() : row_.get();
        const CColor colour = playing ? ch.value : e.kind == Folder::Entry::Kind::Up ? ch.caption : ch.name;
        label(c, f, colour, fit(c, f, name, tr.getWidth(), false), tr, Align::Left);
    }

    // where the rows are in the folder
    const int n = (int)entries.size();
    if (n > rows)
    {
        const CRect track(v.right - 14, v.top + kHeadH + 8, v.right - 9, v.bottom - 10);
        roundBox(c, track, CColor(255, 255, 255, 0x0c), CColor(255, 255, 255, 0), 2.5);
        const double h = std::max(18.0, track.getHeight() * rows / n);
        const double y = track.top + (track.getHeight() - h) * top_ / std::max(1, n - rows);
        roundBox(c, CRect(track.left, y, track.right, y + h), withAlpha(ch.key, 0xb0), withAlpha(ch.key, 0), 2.5);
    }
    setDirty(false);
}

void FileList::onMouseDownEvent(MouseDownEvent& e)
{
    if (!e.buttonState.isLeft()) return;
    e.consumed = true;
    e.ignoreFollowUpMoveAndUpEvents(true);
    const int i = rowAt(e.mousePosition);
    if (i < 0) return;
    const Folder::Entry entry = folder_.entries()[(size_t)i];
    const std::string from = folder_.dir();
    folder_.open(entry);
    if (entry.kind != Folder::Entry::Kind::Wav)
    {
        top_ = 0;
        hot_ = -1;
        // back up: keep the folder we came from in view
        reveal(entry.kind == Folder::Entry::Kind::Up ? folder_.indexOf(from) : -1);
    }
    invalid();
}

void FileList::onMouseMoveEvent(MouseMoveEvent& e)
{
    const int i = rowAt(e.mousePosition);
    if (i != hot_)
    {
        hot_ = i;
        invalid();
    }
}

void FileList::onMouseExitEvent(MouseExitEvent& e)
{
    hot_ = -1;
    invalid();
    e.consumed = true;
}

void FileList::onMouseWheelEvent(MouseWheelEvent& e)
{
    e.consumed = true;
    wheel_ += (e.flags & MouseWheelEvent::PreciseDeltas) ? e.deltaY * 0.3 : e.deltaY;
    const int steps = (int)wheel_;
    if (steps == 0) return;
    wheel_ -= steps;
    top_ -= steps;
    reveal(-1);
    hot_ = rowAt(e.mousePosition);
    invalid();
}

// ----------------------------------------------------------------------------------- FileButtons

FileButtons::FileButtons(Model& model, Folder& folder, const CRect& rect) : CView(rect), model_(model), folder_(folder)
{
    font_ = makeOwned<CFontDesc>(model_.layout.chrome.uiFont.c_str(), 19);
    small_ = makeOwned<CFontDesc>(model_.layout.chrome.uiRegularFont.c_str(), 17);
}

// in the MPC's three browser slots (141 units each): Load, then Prev and Next, then the hint
CRect FileButtons::rect(Button b) const
{
    const CRect v = getViewSize();
    const double slot = model_.layout.slot.focus.bottom + 3;   // a slot's height
    switch (b)
    {
        case Button::Load: return CRect(v.left + 18, v.top + 40, v.right - 18, v.top + 104);
        case Button::Prev: return CRect(v.left + 18, v.top + slot + 40, v.getCenter().x - 5, v.top + slot + 104);
        case Button::Next: return CRect(v.getCenter().x + 5, v.top + slot + 40, v.right - 18, v.top + slot + 104);
        case Button::None: break;
    }
    return CRect();
}

FileButtons::Button FileButtons::at(const CPoint& p) const
{
    for (Button b : {Button::Load, Button::Prev, Button::Next})
        if (rect(b).pointInside(p)) return b;
    return Button::None;
}

void FileButtons::draw(CDrawContext* c)
{
    const Chrome& ch = model_.layout.chrome;
    const CRect v = getViewSize();
    auto button = [&](Button b, const std::string& text, bool accent) {
        const bool hot = hot_ == b;
        roundBox(c, rect(b), withAlpha(accent ? ch.key : CColor(255, 255, 255), hot ? 0x30 : (accent ? 0x1c : 0x0c)),
                 withAlpha(ch.key, hot ? 0xdd : 0x77), 10);
        label(c, font_, hot ? ch.value : ch.name, text, rect(b), Align::Centre);
    };
    button(Button::Load, "LOAD " + folder_.noun(), true);
    button(Button::Prev, "PREV", false);
    button(Button::Next, "NEXT", false);
    const double slot = model_.layout.slot.focus.bottom + 3;
    label(c, small_, ch.caption, "or drop a WAV file", CRect(v.left + 18, v.top + 2 * slot + 40, v.right - 18, v.top + 2 * slot + 70),
          Align::Centre);
    label(c, small_, ch.caption, "anywhere on " + model_.layout.name,
          CRect(v.left + 18, v.top + 2 * slot + 70, v.right - 18, v.top + 2 * slot + 100), Align::Centre);
    setDirty(false);
}

void FileButtons::onMouseDownEvent(MouseDownEvent& e)
{
    if (!e.buttonState.isLeft()) return;
    const Button b = at(e.mousePosition);
    if (b == Button::None) return;
    e.consumed = true;
    e.ignoreFollowUpMoveAndUpEvents(true);
    if (b == Button::Load) chooseFile();
    else folder_.step(b == Button::Next ? 1 : -1);
    invalid();
}

void FileButtons::onMouseMoveEvent(MouseMoveEvent& e)
{
    const Button b = at(e.mousePosition);
    if (b != hot_)
    {
        hot_ = b;
        invalid();
    }
}

void FileButtons::onMouseExitEvent(MouseExitEvent& e)
{
    hot_ = Button::None;
    invalid();
    e.consumed = true;
}

void FileButtons::chooseFile()
{
    auto* selector = CNewFileSelector::create(getFrame(), CNewFileSelector::kSelectFile);
    if (!selector) return;
    selector->setTitle(("Choose a WAV for " + model_.layout.name).c_str());
    selector->addFileExtension(CFileExtension("WAV audio", "wav", "audio/wav"));
#if defined(_WIN32)
    std::string initial = folder_.dir();   // the shell parses only backslashes; "" (the drives) opens its default
    for (char& ch : initial) if (ch == '/') ch = '\\';
    if (initial.size() == 2 && initial[1] == ':') initial += '\\';
    selector->setInitialDirectory(initial.c_str());
#else
    selector->setInitialDirectory(folder_.dir().c_str());
#endif
    // the dialog may outlive this view (the window closes): reach the plugin, not the editor
    DesktopHooks* hooks = model_.core().hooks();
    selector->run([hooks](CNewFileSelector* s) {
        if (hooks && s->getNumSelectedFiles() > 0) hooks->loadFile(s->getSelectedFile(0));
    });
    selector->forget();
}

// -------------------------------------------------------------------------------------- FileDrop

std::string FileDrop::firstWav(IDataPackage* drag)
{
    if (!drag) return std::string();
    for (uint32_t i = 0; i < drag->getCount(); ++i)
    {
        const void* buffer = nullptr;
        IDataPackage::Type type = IDataPackage::kError;
        const uint32_t size = drag->getData(i, buffer, type);
        if (type != IDataPackage::kFilePath || !buffer) continue;
        const char* s = static_cast<const char*>(buffer);
        const std::string path(s, ::strnlen(s, size));
        if (isWav(path)) return path;
    }
    return std::string();
}

DragOperation FileDrop::onDragEnter(DragEventData data)
{
    accepts_ = !firstWav(data.drag).empty();
    hover_(accepts_);
    return accepts_ ? DragOperation::Copy : DragOperation::None;
}

DragOperation FileDrop::onDragMove(DragEventData) { return accepts_ ? DragOperation::Copy : DragOperation::None; }

void FileDrop::onDragLeave(DragEventData)
{
    accepts_ = false;
    hover_(false);
}

bool FileDrop::onDrop(DragEventData data)
{
    const std::string path = firstWav(data.drag);
    accepts_ = false;
    hover_(false);
    if (path.empty()) return false;
    folder_.load(path);
    dropped_();
    return true;
}

}  // namespace peacock::editor
