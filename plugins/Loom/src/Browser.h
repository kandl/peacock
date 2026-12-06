// Browser.h - Loom's sample browser: walk the MPC's drives with parameters and load any WAV as
// the File source, on a loader thread, while the audio thread never blocks, allocates or frees.
// Plume's (plugins/Plume/src/Browser.h), with one addition: the loader thread also runs a Worker
// (Loom's Smear renderer, Smear.h) in slices between its own jobs, so one thread per instance
// does all the heavy work and a Source the Worker reads cannot be freed under it (the bins
// are emptied at the top of a pass, before the Worker's slice).
//
// SPDX-License-Identifier: MIT
//
// Three threads, and what each one owns:
//   loader   one per instance, started by the first prepare(), joined by the destructor (which
//            wakes it and cancels a file it is reading, so closing does not wait). Reads
//            folders and decodes WAVs. Changes the model (folder listing, file path, status)
//            under mutex_, and posts each change to the audio thread as a new immutable View.
//            A loaded file is posted the same way, as a Source.
//   audio    takes posted Views and Sources at block start through two lock-free mailboxes. It is
//            the only thread that writes the parameters the browser drives (Browse, Source, Open,
//            Back, the rows, File, Status, the waveform) and reports them to the host. It never
//            frees: what it replaces goes into a bin that the loader empties.
//   UI       display text reads the View the audio thread made current, under mutex_, so the
//            loader cannot free it mid-read. State save reads it too. State load re-reads the
//            saved folder at once and queues the saved file for the loader.
//
// Because only the audio thread swaps Views and writes parameters, the folder on screen and the
// Browse cursor change in the same block, and a host that writes a parameter and reads it back
// between two blocks never sees the loader in between. A state load bumps an epoch: work the
// loader started before it is dropped, so an old click can never land after the restored state.
//
// Top level: the entries of /media (the MPC's drives), plus the drive the plugin was loaded from
// when /media does not already show it. Without /media (a desktop) it is "/", and on Windows the
// drives ("C:", "D:"). Tests set LOOM_BROWSE_ROOT to use their own folder instead, with nothing
// added.

#ifndef LOOM_BROWSER_H
#define LOOM_BROWSER_H

#include "SourceBank.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
  #include "../../../shared/peacock/fs.h"
#else
  #include <dirent.h>
  #include <sys/stat.h>
#endif
#if defined(__linux__)
  #include <sys/resource.h>
  #include <sys/syscall.h>
  #include <unistd.h>
#endif

namespace loom {

constexpr int kMaxEntries = 2048;   // sub-folders + WAVs kept per folder; the rest (last in order) are dropped
constexpr int kTextBytes = 31;      // the framework hands the host at most 31 bytes of display text

enum class EntryKind : uint8_t { Up, Dir, Wav };   // also the listing order

struct Entry
{
    std::string name;   // as on disk
    std::string path;   // absolute; for Up the folder above ("" = the top level)
    EntryKind kind;
};

struct Listing
{
    uint32_t id = 0;            // names this listing in an Open press
    std::string dir;            // "" = the top level
    std::vector<Entry> entries; // Up, folders, WAVs; each group case-insensitive A..Z
    int dropped = 0;            // entries past kMaxEntries
};

// What the screen shows. Immutable once posted.
struct View
{
    std::shared_ptr<const Listing> listing;   // never null
    std::string path;     // the File source's file, saved in the project ("" = none)
    std::string file;     // its name on screen, "" while nothing is loaded
    std::string status;
    int cursor = -1;      // >= 0: move Browse to this entry when the view goes live
    bool toFile = false;  // switch Source to File when the view goes live
};

// Hands heap objects to the audio thread. Producers post (the loader, or the UI thread during a
// state load); the audio thread takes the newest and discards what it replaces into the bin; the
// producer side frees the bin. An object posted and never taken is freed by the next post.
template <typename T>
class Mailbox
{
public:
    ~Mailbox()
    {
        delete posted_.load();
        for (std::atomic<T*>& s : bin_) delete s.load();
    }
    void post(T* t) { delete posted_.exchange(t, std::memory_order_acq_rel); }
    T* peek() const { return posted_.load(std::memory_order_acquire); }   // producer side only
    void empty()
    {
        for (std::atomic<T*>& s : bin_) delete s.exchange(nullptr, std::memory_order_acq_rel);
    }

    // Audio thread.
    T* take() { return posted_.load(std::memory_order_relaxed) ? posted_.exchange(nullptr, std::memory_order_acq_rel) : nullptr; }
    bool binHasRoom() const
    {
        for (const std::atomic<T*>& s : bin_)
            if (s.load(std::memory_order_acquire) == nullptr) return true;
        return false;
    }
    void discard(T* t)   // only after binHasRoom()
    {
        if (t == nullptr) return;
        for (std::atomic<T*>& s : bin_)
            if (s.load(std::memory_order_acquire) == nullptr) { s.store(t, std::memory_order_release); return; }
    }

private:
    std::atomic<T*> posted_{nullptr};
    std::atomic<T*> bin_[8] = {};
};

// ---------------------------------------------------------------------------------------------
// Folders and names
// ---------------------------------------------------------------------------------------------

inline bool hasWavExtension(const std::string& name)
{
    if (name.size() < 5) return false;
    std::string ext = name.substr(name.size() - 4);
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    return ext == ".wav";
}

inline std::string joinPath(const std::string& dir, const std::string& name) { return dir == "/" ? "/" + name : dir + "/" + name; }

inline bool isFolder(const std::string& path)
{
#if defined(_WIN32)
    return peacock::fs::isFolder(path);
#else
    struct stat st;
    return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

inline bool entryBefore(const Entry& a, const Entry& b)
{
    if (a.kind != b.kind) return a.kind < b.kind;
    const size_t n = std::min(a.name.size(), b.name.size());
    for (size_t i = 0; i < n; ++i)
    {
        const int ca = std::tolower((unsigned char)a.name[i]), cb = std::tolower((unsigned char)b.name[i]);
        if (ca != cb) return ca < cb;
    }
    return a.name.size() != b.name.size() ? a.name.size() < b.name.size() : a.name < b.name;
}

// Sub-folders and (unless foldersOnly) *.wav files of dir, hidden ones skipped. False if dir
// cannot be opened.
inline bool readFolder(const std::string& dir, bool foldersOnly, std::vector<Entry>& out)
{
#if defined(_WIN32)
    if (dir.empty())   // the top level: the drives
    {
        for (const std::string& d : peacock::fs::drives()) out.push_back({d, d, EntryKind::Dir});
        return true;
    }
    std::vector<peacock::fs::Item> items;
    if (!peacock::fs::list(dir, items)) return false;
    for (const peacock::fs::Item& it : items)
    {
        if (it.folder) out.push_back({it.name, joinPath(dir, it.name), EntryKind::Dir});
        else if (it.file && !foldersOnly && hasWavExtension(it.name)) out.push_back({it.name, joinPath(dir, it.name), EntryKind::Wav});
    }
    return true;
#else
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) return false;
    while (dirent* e = readdir(d))
    {
        const std::string name = e->d_name;
        if (name.empty() || name[0] == '.') continue;   // also ".", ".." and macOS "._" files
        const std::string path = joinPath(dir, name);
        bool folder = e->d_type == DT_DIR, file = e->d_type == DT_REG;
        if (e->d_type == DT_UNKNOWN || e->d_type == DT_LNK)
        {
            struct stat st;
            if (::stat(path.c_str(), &st) != 0) continue;
            folder = S_ISDIR(st.st_mode);
            file = S_ISREG(st.st_mode);
        }
        if (folder) out.push_back({name, path, EntryKind::Dir});
        else if (file && !foldersOnly && hasWavExtension(name)) out.push_back({name, path, EntryKind::Wav});
    }
    closedir(d);
    return true;
#endif
}

// At most `bytes` bytes, cut on UTF-8 character boundaries with ".." in the middle, so a long
// name keeps both its start and the number at its end ("Hypnosis_Proj..Hype_Kick09").
inline std::string fitText(const std::string& s, size_t bytes)
{
    if (s.size() <= bytes) return s;
    size_t head = (bytes - 2) * 2 / 3;
    while (head > 0 && ((unsigned char)s[head] & 0xC0) == 0x80) --head;
    size_t from = s.size() - (bytes - 2 - head);
    while (from < s.size() && ((unsigned char)s[from] & 0xC0) == 0x80) ++from;
    return s.substr(0, head) + ".." + s.substr(from);
}

inline std::string stem(const std::string& name) { return hasWavExtension(name) ? name.substr(0, name.size() - 4) : name; }

// Row text: "../" for Up, "Drums/" for a folder, the name without .wav for a WAV.
inline std::string entryText(const Entry& e)
{
    switch (e.kind)
    {
        case EntryKind::Up:  return "../";
        case EntryKind::Dir: return fitText(e.name, kTextBytes - 1) + "/";
        default:             return fitText(stem(e.name), kTextBytes);
    }
}

// Browse's 0..1 value spans the whole folder, whatever its size.
inline int cursorIndex(float norm, int count)
{
    if (count <= 1) return 0;
    const int i = (int)std::lround(norm * (float)(count - 1));
    return i < 0 ? 0 : (i >= count ? count - 1 : i);
}

inline void lowerThreadPriority()
{
#if defined(__linux__)
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10);   // this thread only
#elif defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
}

// Background work the loader thread runs in slices (Smear.h). beginPass() runs at the top of
// every pass, where the loader frees what the audio thread discarded; work() does one slice
// and says whether more is waiting (the loader then sleeps 1 ms instead of 15).
class Worker
{
public:
    virtual ~Worker() = default;
    virtual void beginPass() {}
    virtual bool work() = 0;
};

// ---------------------------------------------------------------------------------------------

class Browser
{
public:
    Browser()
    {
        const char* env = std::getenv("LOOM_BROWSE_ROOT");
        testRoot_ = env != nullptr && env[0] != '\0';
#if defined(_WIN32)
        root_ = testRoot_ ? mpc::detail::normaliseSlashes(env) : std::string();   // "": the drives
#else
        root_ = testRoot_ ? mpc::detail::normaliseSlashes(env) : (isFolder("/media") ? "/media" : "/");
#endif
    }
    ~Browser()
    {
        stop();
        delete current_.load();
    }

    void setWorker(Worker* w) { worker_ = w; }   // before start()

    void start()   // UI thread; idempotent
    {
        if (thread_.joinable()) return;
        // The top level at once (unless a state load listed its folder already), so the first
        // block shows it and a state saved right away is what reloading gives back.
        bool listed;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            listed = listing_ != nullptr;
        }
        if (!listed)
        {
            auto top = std::make_shared<Listing>();
            list("", *top);
            std::lock_guard<std::mutex> lock(mutex_);
            if (!listing_)
            {
                adopt(top);
                post(0, false);
            }
        }
        thread_ = std::thread([this] { run(); });
    }
    void stop()
    {
        {
            std::lock_guard<std::mutex> lock(wakeMutex_);
            stop_.store(true, std::memory_order_release);
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    // ---- audio thread ----------------------------------------------------------------------

    Mailbox<Source> sources;   // loaded files (an empty Source unloads)

    // Makes the newest posted View current. Says which of its texts differ from the View it
    // replaced, so only those are reported to the host.
    struct Taken
    {
        const View* view = nullptr;   // nullptr: nothing new
        bool fileChanged = false, statusChanged = false;
    };
    Taken takeView()
    {
        Taken t;
        if (!views_.binHasRoom()) return t;
        View* v = views_.take();
        if (v == nullptr) return t;
        View* old = current_.exchange(v, std::memory_order_acq_rel);
        t.view = v;
        t.fileChanged = old == nullptr || old->file != v->file;   // compared before the bin, where the loader frees it
        t.statusChanged = old == nullptr || old->status != v->status;
        views_.discard(old);
        return t;
    }
    const View* view() const { return current_.load(std::memory_order_relaxed); }
    // Open on entry `index` of the listing the screen shows, and Back. The loader takes presses in
    // the order they came, through a ring of kPressSlots; a press that finds the ring full (16 in
    // one 15 ms loader pass) is dropped.
    void pressOpen(uint32_t listingId, int index) { press(((listingId & kIdMask) << 12) | (uint32_t)index); }
    void pressBack() { press(kBackPress); }

    // ---- UI thread -------------------------------------------------------------------------

    // A file chosen on the desktop (a file dialog, a drop): the loader lists its folder with the
    // cursor on it and loads it as if it had been opened there. False if it is not a .wav.
    bool open(const std::string& chosen)
    {
#if defined(_WIN32)
        const std::string path = peacock::fs::normalise(chosen);   // a dialog or a drop gives C:\...
        if (!peacock::fs::isAbsolute(path) || !hasWavExtension(path)) return false;
#else
        const std::string& path = chosen;
        if (path.empty() || path[0] != '/' || !hasWavExtension(path)) return false;
#endif
        std::lock_guard<std::mutex> lock(mutex_);
        pendingOpen_ = path;
        return true;
    }
    // The file chosen last ("" for none), and the loader's status, as the loader has them now.
    std::string chosenFile()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return path_;
    }
    std::string status()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return status_;
    }

    // The folder a listing shows, for the screen: "drives" at the top level, else the path below
    // the top level, its end kept when it is too long ("..Samples/Drums").
    std::string where(const Listing& l) const
    {
        if (l.dir.empty()) return "drives";
        std::string s = l.dir;
        if (root_ != "/" && s.compare(0, root_.size() + 1, root_ + "/") == 0) s.erase(0, root_.size() + 1);
        if (s.size() <= kTextBytes) return s;
        size_t from = s.size() - (kTextBytes - 2);
        while (from < s.size() && ((unsigned char)s[from] & 0xC0) == 0x80) ++from;
        return ".." + s.substr(from);
    }

    // f(const View* or nullptr), with the current View held alive.
    template <typename F>
    void read(F&& f)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        f(current_.load(std::memory_order_acquire));
    }

    // "LOMB" | u8 version 1 | u32 n, folder | u32 n, file path
    void save(std::vector<uint8_t>& out)
    {
        std::string dir, path;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (const View* v = current_.load(std::memory_order_acquire)) { dir = v->listing->dir; path = v->path; }
            else { dir = listing_ ? listing_->dir : std::string(); path = path_; }   // not processed yet
        }
        out.insert(out.end(), {'L', 'O', 'M', 'B', 1});
        for (const std::string* s : {&dir, &path})
        {
            const uint32_t n = (uint32_t)s->size();
            for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(n >> (8 * i)));
            out.insert(out.end(), s->begin(), s->end());
        }
    }

    void restore(const uint8_t* data, size_t size)
    {
        std::string dir, path;
        size_t pos = 5;
        auto field = [&](std::string& s) {
            if (pos + 4 > size) return false;
            const uint32_t n = le32(data + pos);
            pos += 4;
            if (n > size - pos) return false;
            s.assign((const char*)data + pos, n);
            pos += n;
            return true;
        };
        if (size < 5 || std::memcmp(data, "LOMB", 4) != 0 || data[4] != 1 || !field(dir) || !field(path)) return;

        auto fresh = std::make_shared<Listing>();
        if (!list(dir, *fresh)) list("", *fresh);   // the saved folder is gone: the top level

        std::lock_guard<std::mutex> lock(mutex_);
        ++epoch_;
        pressesBefore_ = pressWrite_.load(std::memory_order_acquire);
        pendingLoad_.clear();
        pendingOpen_.clear();
        if (!listing_ || !sameEntries(*listing_, *fresh)) adopt(fresh);
        if (path.empty())
        {
            if (loaded_ || !path_.empty()) sources.post(new Source());
            path_.clear();
            loaded_ = false;
        }
        else if (path != path_ || !loaded_)
        {
            pendingLoad_ = path;
        }
        post(-1, false);
    }

private:
    static constexpr uint32_t kPressSlots = 16, kBackPress = 0x80000000u, kIdMask = 0x7FFFFu;   // index: 12 bits

    void press(uint32_t p)   // audio thread
    {
        const uint32_t w = pressWrite_.load(std::memory_order_relaxed);
        if (w - pressRead_.load(std::memory_order_acquire) >= kPressSlots) return;
        presses_[w % kPressSlots].store(p, std::memory_order_relaxed);
        pressWrite_.store(w + 1, std::memory_order_release);
    }

    // dir "" = the top level. False if the folder cannot be read (the top level always reads).
    bool list(const std::string& dir, Listing& out) const
    {
        out.dir = dir;
        out.entries.clear();
        if (dir.empty())
        {
            readFolder(root_, true, out.entries);
            if (!testRoot_) addPluginDrive(out.entries);
        }
        else if (!readFolder(dir, false, out.entries))
        {
            return false;
        }
        std::sort(out.entries.begin(), out.entries.end(), entryBefore);
        out.dropped = std::max(0, (int)out.entries.size() - kMaxEntries);
        if (out.dropped > 0) out.entries.resize(kMaxEntries);
        if (!dir.empty()) out.entries.insert(out.entries.begin(), Entry{"..", parentOf(dir), EntryKind::Up});
        return true;
    }

    // The drive the plugin runs from (/sdcard on the MPC) when the root does not list it already.
    void addPluginDrive(std::vector<Entry>& entries) const
    {
#if defined(_WIN32)
        (void)entries;   // the drives are the top level already
#else
        const std::string& folder = mpc::pluginFolder();
        if (folder.size() < 2 || folder[0] != '/' || folder.compare(0, root_.size() + 1, root_ + "/") == 0) return;
        const std::string drive = folder.substr(0, folder.find('/', 1));
        struct stat d;
        if (::stat(drive.c_str(), &d) != 0 || !S_ISDIR(d.st_mode)) return;
        for (const Entry& e : entries)
        {
            struct stat st;
            if (::stat(e.path.c_str(), &st) == 0 && st.st_dev == d.st_dev && st.st_ino == d.st_ino) return;
        }
        entries.push_back({drive.substr(1), drive, EntryKind::Dir});
#endif
    }

    // Up from a drive, or from anything directly in the root or in "/", is the top level.
    std::string parentOf(const std::string& dir) const
    {
        const std::string p = mpc::detail::parentOf(dir);
        return p.empty() || p == "/" || p == root_ ? std::string() : p;
    }

    static bool sameEntries(const Listing& a, const Listing& b)
    {
        if (a.dir != b.dir || a.entries.size() != b.entries.size()) return false;
        for (size_t i = 0; i < a.entries.size(); ++i)
            if (a.entries[i].name != b.entries[i].name || a.entries[i].kind != b.entries[i].kind) return false;
        return true;
    }

    static std::string folderStatus(const Listing& l)
    {
        if (l.dir.empty() && l.entries.empty()) return "no drives";
        if (l.dropped > 0) return "first " + std::to_string(kMaxEntries) + " shown";
        if (!l.dir.empty() && l.entries.size() == 1) return "no WAVs here";
        return std::string();
    }

    // ---- model, under mutex_ ----------------------------------------------------------------

    void adopt(const std::shared_ptr<Listing>& l)
    {
        l->id = ++listingIds_;
        listing_ = l;
        status_ = folderStatus(*l);
    }

    void post(int cursor, bool toFile)
    {
        static const std::shared_ptr<const Listing> none = std::make_shared<Listing>();
        View* v = new View;
        v->listing = listing_ ? listing_ : none;
        v->path = path_;
        v->file = loaded_ ? fitText(stem(mpc::detail::baseNameOf(path_)), kTextBytes) : std::string();
        v->status = status_;
        v->cursor = cursor;
        v->toFile = toFile;
        // A view the audio thread has not taken yet is replaced: keep what it still had to do.
        // (Both requests are idempotent, so one the audio thread takes meanwhile may run twice.)
        if (const View* p = views_.peek())
        {
            if (v->cursor < 0 && p->listing == v->listing) v->cursor = p->cursor;
            v->toFile = v->toFile || p->toFile;
        }
        views_.post(v);
    }

    // ---- loader thread ----------------------------------------------------------------------

    void run()
    {
        lowerThreadPriority();
        uint32_t epoch = 0;
        while (!stop_.load(std::memory_order_acquire))
        {
            std::string load, open;
            bool listTop = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                views_.empty();
                if (epoch != epoch_)   // presses from before a state load are dropped
                {
                    epoch = epoch_;
                    if ((int32_t)(pressesBefore_ - pressRead_.load(std::memory_order_relaxed)) > 0)
                        pressRead_.store(pressesBefore_, std::memory_order_release);
                }
                load.swap(pendingLoad_);
                open.swap(pendingOpen_);
                listTop = !listing_;
            }
            sources.empty();
            if (worker_ != nullptr) worker_->beginPass();

            if (listTop) navigate("", "", epoch);
            if (!load.empty()) loadFile(load, false, epoch);
            if (!open.empty())
            {
                navigate(mpc::detail::parentOf(open), open, epoch);
                loadFile(open, true, epoch);
            }
            for (uint32_t r = pressRead_.load(std::memory_order_relaxed); r != pressWrite_.load(std::memory_order_acquire); ++r)
            {
                const uint32_t p = presses_[r % kPressSlots].load(std::memory_order_relaxed);
                pressRead_.store(r + 1, std::memory_order_release);
                if (p == kBackPress) goUp(epoch);
                else openEntry(p, epoch);
            }
            const bool busy = worker_ != nullptr && worker_->work();
            std::unique_lock<std::mutex> wait(wakeMutex_);   // 15 ms (1 ms while the Worker has more), or until stop()
            wake_.wait_for(wait, std::chrono::milliseconds(busy ? 1 : 15), [this] { return stop_.load(std::memory_order_acquire); });
        }
    }

    void openEntry(uint32_t target, uint32_t epoch)
    {
        const uint32_t id = target >> 12;
        const size_t index = target & 0xFFFu;
        Entry e;
        std::string from;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (epoch != epoch_ || !listing_ || (listing_->id & kIdMask) != id || index >= listing_->entries.size()) return;
            e = listing_->entries[index];
            from = listing_->dir;
        }
        if (e.kind == EntryKind::Wav) loadFile(e.path, true, epoch);
        else navigate(e.path, e.kind == EntryKind::Up ? from : std::string(), epoch);
    }

    void goUp(uint32_t epoch)
    {
        std::string from;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!listing_ || listing_->dir.empty()) return;
            from = listing_->dir;
        }
        navigate(parentOf(from), from, epoch);
    }

    // Lists dir and puts the cursor on `select` (the folder we came up from, or a file opened on
    // the desktop) if it is there, else on the first entry after Up.
    void navigate(const std::string& dir, const std::string& select, uint32_t epoch)
    {
        auto l = std::make_shared<Listing>();
        const bool ok = list(dir, *l);
        std::lock_guard<std::mutex> lock(mutex_);
        if (epoch != epoch_) return;
        if (!ok)
        {
            status_ = "cannot open";
            post(-1, false);
            return;
        }
        adopt(l);
        int cursor = l->entries.size() > 1 && l->entries[0].kind == EntryKind::Up ? 1 : 0;
        for (size_t i = 0; i < l->entries.size(); ++i)
            if (!select.empty() && l->entries[i].kind != EntryKind::Up && l->entries[i].path == select) cursor = (int)i;
        post(cursor, false);
    }

    // Opened from the browser (fromBrowser): on success Source switches to File; on failure the
    // file that was playing stays. Restored from a project: on failure the File source is emptied
    // (it plays Aurora) and the path stays, so saving the project again keeps it.
    void loadFile(const std::string& path, bool fromBrowser, uint32_t epoch)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (epoch != epoch_) return;
            status_ = "loading...";
            post(-1, false);
        }
        std::unique_ptr<Source> src(new Source());
        std::string status;
        const bool ok = buildFile(path, *src, status, &stop_);
        std::lock_guard<std::mutex> lock(mutex_);
        if (epoch != epoch_ || stop_.load(std::memory_order_relaxed)) return;
        status_ = status;
        if (ok || !fromBrowser)
        {
            sources.post(ok ? src.release() : new Source());
            path_ = path;
            loaded_ = ok;
        }
        post(-1, ok && fromBrowser);
    }

    static bool buildFile(const std::string& path, Source& src, std::string& status, const std::atomic<bool>* stop)
    {
        MonoWav w;
        switch (readMonoWav(path, kMaxSeconds, kMaxFrames, w, stop))
        {
            case WavStatus::Missing:     status = "file missing"; return false;
            case WavStatus::CannotRead:  status = "cannot read"; return false;
            case WavStatus::NotWav:      status = "not a WAV"; return false;
            case WavStatus::Unsupported: status = "unsupported WAV"; return false;
            case WavStatus::Ok:          break;
        }
        const double seconds = (double)w.samples.size() / w.rate;
        const bool truncated = w.truncated;
        if (w.samples.size() < 256) { status = "too short"; return false; }
        if (!detail::build(std::move(w.samples), w.rate, kFileRoot, src, false, stop)) { status = "silent"; return false; }
        char buf[32];
        if (truncated) std::snprintf(buf, sizeof(buf), "first %.0f s used", seconds);
        else std::snprintf(buf, sizeof(buf), "loaded %.1f s", seconds);
        status = buf;
        return true;
    }

    std::string root_;
    bool testRoot_ = false;
    Worker* worker_ = nullptr;

    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::mutex wakeMutex_;              // the loader's pause between passes; stop() cuts it short
    std::condition_variable wake_;

    // Audio thread -> loader: presses, in order (one writer, one reader).
    std::atomic<uint32_t> presses_[kPressSlots] = {};
    std::atomic<uint32_t> pressWrite_{0}, pressRead_{0};

    // Loader and UI thread -> audio thread.
    Mailbox<View> views_;
    std::atomic<View*> current_{nullptr};   // written by the audio thread only

    // The model. Loader and UI thread, under mutex_ (the audio thread never takes it).
    std::mutex mutex_;
    std::shared_ptr<const Listing> listing_;
    std::string path_;          // the File source's file (see View::path)
    bool loaded_ = false;       // path_ is what the audio thread plays (or will once it takes it)
    std::string status_;
    std::string pendingLoad_;   // a restored file for the loader
    std::string pendingOpen_;   // a file chosen on the desktop, for the loader
    uint32_t epoch_ = 0;        // bumped by every state load
    uint32_t pressesBefore_ = 0;   // pressWrite_ at the last state load
    uint32_t listingIds_ = 0;
};

} // namespace loom

#endif // LOOM_BROWSER_H
