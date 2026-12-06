// fs.h - the few file-system calls the plugins and the desktop editor make, on POSIX and Windows.
//
// SPDX-License-Identifier: MIT
//
// Paths are UTF-8 with '/' separators everywhere, as in the SDK (mpc_resources.h). On Windows a
// path is absolute when it starts with a drive ("C:/Samples") or is a UNC path ("//server/share"),
// and it is widened to UTF-16 for the system calls, so folder and file names in any language
// work. There is no single root on Windows: the drives are the top level (drives()).
//
// On POSIX these are the plain calls (opendir, stat, fopen). The MPC build only reaches this
// header through code that keeps its own POSIX path, so nothing here changes how the MPC runs.

#ifndef PEACOCK_FS_H
#define PEACOCK_FS_H

#include <cstdio>
#include <string>
#include <vector>

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>
#else
  #include <dirent.h>
  #include <sys/stat.h>
#endif

namespace peacock::fs {

// Trailing slashes dropped ("C:/" -> "C:", "/" stays), and on Windows backslashes to '/' (on POSIX
// a backslash is part of a name).
inline std::string normalise(std::string s)
{
#if defined(_WIN32)
    for (char& c : s) if (c == '\\') c = '/';
#endif
    while (s.size() > 1 && s.back() == '/') s.pop_back();
    return s;
}

#if defined(_WIN32)

inline std::wstring widen(const std::string& s)
{
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

inline std::string narrow(const std::wstring& w)
{
    if (w.empty()) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

inline bool isDriveLetter(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

// "C:" alone names the drive's current folder to Windows; "C:/" names its root.
inline std::wstring systemPath(const std::string& path)
{
    std::string p = path;
    if (p.size() == 2 && p[1] == ':' && isDriveLetter(p[0])) p += '/';
    return widen(p);
}

#endif

inline bool isAbsolute(const std::string& path)
{
#if defined(_WIN32)
    if (path.size() >= 2 && path[1] == ':' && isDriveLetter(path[0])) return path.size() == 2 || path[2] == '/' || path[2] == '\\';
    return path.size() >= 2 && (path[0] == '/' || path[0] == '\\') && (path[1] == '/' || path[1] == '\\');
#else
    return !path.empty() && path[0] == '/';
#endif
}

inline std::FILE* open(const std::string& path, const char* mode)
{
#if defined(_WIN32)
    if (std::FILE* f = _wfopen(systemPath(path).c_str(), widen(mode).c_str())) return f;
    // the SDK's own paths (mpc::contentPath) come from GetModuleFileNameA, in the ANSI code page
    return std::fopen(path.c_str(), mode);
#else
    return std::fopen(path.c_str(), mode);
#endif
}

inline bool isFolder(const std::string& path)
{
#if defined(_WIN32)
    const DWORD a = GetFileAttributesW(systemPath(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat st;
    return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

struct Item
{
    std::string name;
    bool folder = false, file = false;
};

// The entries of dir, without ".", ".." and hidden ones (a leading '.'; on Windows also the
// hidden and system attributes, which covers the junctions in a user's folder). False if dir
// cannot be opened.
inline bool list(const std::string& dir, std::vector<Item>& out)
{
#if defined(_WIN32)
    std::wstring pattern = systemPath(dir);
    if (!pattern.empty() && pattern.back() != L'/' && pattern.back() != L'\\') pattern += L'/';
    pattern += L'*';
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return false;
    do
    {
        if (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) continue;
        const std::string name = narrow(fd.cFileName);
        if (name.empty() || name[0] == '.') continue;
        Item it;
        it.name = name;
        it.folder = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        it.file = !it.folder;
        out.push_back(std::move(it));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
#else
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) return false;
    while (dirent* e = readdir(d))
    {
        const std::string name = e->d_name;
        if (name.empty() || name[0] == '.') continue;
        Item it;
        it.name = name;
        it.folder = e->d_type == DT_DIR;
        it.file = e->d_type == DT_REG;
        if (e->d_type == DT_UNKNOWN || e->d_type == DT_LNK)
        {
            struct stat st;
            const std::string path = dir == "/" ? "/" + name : dir + "/" + name;
            if (::stat(path.c_str(), &st) != 0) continue;
            it.folder = S_ISDIR(st.st_mode);
            it.file = S_ISREG(st.st_mode);
        }
        out.push_back(std::move(it));
    }
    closedir(d);
    return true;
#endif
}

// The drives as top-level folders ("C:", "D:"), on Windows; nothing elsewhere.
inline std::vector<std::string> drives()
{
    std::vector<std::string> out;
#if defined(_WIN32)
    const DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
    {
        if (!(mask & (1u << i))) continue;
        const std::string d = std::string(1, (char)('A' + i)) + ":";
        const UINT type = GetDriveTypeW(widen(d + "/").c_str());
        if (type != DRIVE_NO_ROOT_DIR && type != DRIVE_UNKNOWN) out.push_back(d);
    }
#endif
    return out;
}

}  // namespace peacock::fs

#endif
