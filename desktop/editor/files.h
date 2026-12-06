// files.h - the desktop's way to a sample file (docs/VST3.md, "Samples on the desktop").
//
// SPDX-License-Identifier: MIT
//
// On the MPC, Plume walks the drives with parameters (Browse, Open, Back) and its touch skin shows
// the rows. On a computer the editor does it with the file system directly: a folder list where
// the MPC shows its rows, Load (a file dialog) and Prev/Next where its three browser controls sit,
// and a WAV dropped anywhere on the editor. Every way ends in DesktopHooks::loadFile, which hands
// the path to the plugin's own loader thread, so the MPC's code loads and plays the file and the
// project saves it as before.

#ifndef PEACOCK_EDITOR_FILES_H
#define PEACOCK_EDITOR_FILES_H

#include "controls.h"

#include "vstgui/lib/dragging.h"

#include <functional>
#include <string>
#include <vector>

namespace peacock {
class DesktopHooks;
}

namespace peacock::editor {

// One folder as the editor lists it: up, sub-folders, then WAVs, each A..Z ignoring case.
class Folder
{
public:
    struct Entry
    {
        enum class Kind { Up, Dir, Wav } kind;
        std::string name, path;
    };

    explicit Folder(DesktopHooks& hooks) : hooks_(hooks) {}

    // The folder of the file playing, else ~/Music, else ~.
    void start();
    bool list(const std::string& dir);
    // Follows the plugin: when the file it plays changes, list that file's folder. True if anything changed.
    bool follow();

    const std::string& dir() const { return dir_; }
    const std::vector<Entry>& entries() const { return entries_; }
    const std::string& playing() const { return playing_; }
    int indexOf(const std::string& path) const;

    void open(const Entry& e);           // a folder lists it, a WAV loads it
    void step(int by);                   // the WAV before or after the one playing, in this folder
    void load(const std::string& path);  // a WAV from a dialog or a drop
    std::string status();
    std::string noun() const;            // what the plugin calls the file, upper case: "SAMPLE"

private:
    DesktopHooks& hooks_;
    std::string dir_, playing_;
    std::vector<Entry> entries_;
};

class FileList : public CView, public Live
{
public:
    FileList(Model& model, Folder& folder, const CRect& rect);
    void refresh() override;
    void draw(CDrawContext* c) override;
    void onMouseDownEvent(MouseDownEvent& e) override;
    void onMouseMoveEvent(MouseMoveEvent& e) override;
    void onMouseExitEvent(MouseExitEvent& e) override;
    void onMouseWheelEvent(MouseWheelEvent& e) override;

private:
    int visibleRows() const;
    int rowAt(const CPoint& p) const;
    void reveal(int index);

    Model& model_;
    Folder& folder_;
    SharedPointer<CFontDesc> head_, row_, rowBold_;
    int top_ = 0, hot_ = -1;
    double wheel_ = 0.0;
    std::string shownDir_, shownPlaying_;
};

class FileButtons : public CView, public Live
{
public:
    FileButtons(Model& model, Folder& folder, const CRect& rect);
    void refresh() override {}
    void draw(CDrawContext* c) override;
    void onMouseDownEvent(MouseDownEvent& e) override;
    void onMouseMoveEvent(MouseMoveEvent& e) override;
    void onMouseExitEvent(MouseExitEvent& e) override;

private:
    enum class Button { None, Load, Prev, Next };
    CRect rect(Button b) const;
    Button at(const CPoint& p) const;
    void chooseFile();

    Model& model_;
    Folder& folder_;
    SharedPointer<CFontDesc> font_, small_;
    Button hot_ = Button::None;
};

// Accepts WAV files dragged onto a page and loads the first; the page shows that it would.
class FileDrop : public DropTargetAdapter, public NonAtomicReferenceCounted
{
public:
    FileDrop(Folder& folder, std::function<void(bool)> hover, std::function<void()> dropped)
    : folder_(folder), hover_(std::move(hover)), dropped_(std::move(dropped))
    {
    }
    DragOperation onDragEnter(DragEventData data) override;
    DragOperation onDragMove(DragEventData data) override;
    void onDragLeave(DragEventData data) override;
    bool onDrop(DragEventData data) override;

private:
    static std::string firstWav(IDataPackage* drag);
    Folder& folder_;
    std::function<void(bool)> hover_;
    std::function<void()> dropped_;
    bool accepts_ = false;
};

}  // namespace peacock::editor

#endif
