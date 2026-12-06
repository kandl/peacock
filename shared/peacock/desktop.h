// peacock/desktop.h - what a plugin offers only on the desktop, where a mouse and a file system are.
//
// SPDX-License-Identifier: MIT
//
// The MPC build never calls any of this: the MPC host knows nothing of it, and its touch skin
// reaches everything through parameters. The desktop editor looks a plugin up with dynamic_cast
// and uses what it finds. Every method is called from the UI thread and must not block it.

#ifndef PEACOCK_DESKTOP_H
#define PEACOCK_DESKTOP_H

#include <string>

namespace peacock {

class DesktopHooks
{
public:
    virtual ~DesktopHooks() = default;

    // ----- a sample file the plugin plays (Plume) --------------------------
    virtual bool acceptsFiles() const { return false; }
    // What the file is to the plugin, in lower case: the editor's Load button and drop hint name it
    // ("load sample", Patina's "load texture").
    virtual const char* fileNoun() const { return "sample"; }
    // Queue a WAV to load and play. Returns false only if the path is plainly not loadable (not a
    // .wav); the load itself runs on the plugin's own thread, and fileStatus() tells how it went.
    virtual bool loadFile(const std::string& path) { (void)path; return false; }
    // The file chosen last ("" for none) and the loader's short status ("loaded 4.2 s", "not a WAV").
    virtual std::string currentFile() { return std::string(); }
    virtual std::string fileStatus() { return std::string(); }
};

}  // namespace peacock

#endif
