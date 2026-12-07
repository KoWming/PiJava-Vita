#pragma once

#include "../n1_paths.h"
#include <psp2/io/dirent.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <sys/stat.h>
#include <unordered_set>
#include <vector>

namespace vita_game_scan {

struct Result {
    bool success = false;
    std::vector<n1paths::GameEntry> items;
    // All positive sceIoDread rows, not just names ending in .jar.
    std::size_t rows = 0;
    // Only candidate JARs whose directory metadata cannot establish the type.
    std::size_t metadata_stat_fallbacks = 0;
};

namespace detail {

class Directory {
public:
    explicit Directory(SceUID fd) : fd_(fd) {}
    ~Directory() { if (fd_ >= 0) sceIoDclose(fd_); }
    Directory(const Directory&) = delete;
    Directory& operator=(const Directory&) = delete;

    int close() {
        const SceUID fd = fd_;
        fd_ = -1;
        return sceIoDclose(fd);
    }

private:
    SceUID fd_;
};

inline bool jar_name(const std::string& name) {
    if (name.size() <= 4) return false;
    const std::size_t start = name.size() - 4;
    const char suffix[] = ".jar";
    for (std::size_t i = 0; i != 4; ++i) {
        unsigned char c = static_cast<unsigned char>(name[start + i]);
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c != static_cast<unsigned char>(suffix[i])) return false;
    }
    return true;
}

} // namespace detail

// Scan only <root>/games, preserving n1paths labels, paths and binary ordering.
// No partial list is published on native open/read/close failure: callers can
// fall back to n1paths::scan_games. This helper neither logs nor writes files.
inline Result scan_games(const std::string& root) {
    Result result;
    const std::string dir = root + "/games";
    const SceUID fd = sceIoDopen(dir.c_str());
    if (fd < 0) return result;
    detail::Directory directory(fd);
    std::vector<n1paths::GameEntry> items;

    for (;;) {
        // Dread fills d_stat as well as d_name. Reset each row so omitted or
        // unknown mode bits cannot accidentally reuse the previous file type.
        SceIoDirent entry{};
        const int status = sceIoDread(fd, &entry);
        if (status < 0) return result;
        if (status == 0) break;
        ++result.rows;
        const char* const name_end = std::find(
            entry.d_name, entry.d_name + sizeof(entry.d_name), '\0');
        if (name_end == entry.d_name + sizeof(entry.d_name)) return result;
        const std::string name(static_cast<const char*>(entry.d_name), name_end);
        if (!detail::jar_name(name)) continue;
        if (SCE_S_ISDIR(entry.d_stat.st_mode)) continue;

        const std::string path = dir + "/" + name;
        int64_t fsize = int64_t(entry.d_stat.st_size);
        const SceDateTime& mt = entry.d_stat.st_mtime;
        int64_t fmtime = (int64_t(mt.year) << 26) | (int64_t(mt.month) << 22) |
                         (int64_t(mt.day) << 17) | (int64_t(mt.hour) << 12) |
                         (int64_t(mt.minute) << 6) | int64_t(mt.second);
        if (!SCE_S_ISREG(entry.d_stat.st_mode)) {
            // POSIX stat intentionally follows symbolic links, exactly like
            // n1paths::is_jar_file. Unknown metadata also takes this safe path.
            ++result.metadata_stat_fallbacks;
            struct stat st{};
            if (::stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            fsize = int64_t(st.st_size);
            fmtime = int64_t(st.st_mtime);
        }
        items.push_back({name, path, false, true, fsize, fmtime});
    }

    if (directory.close() < 0) return result;
    std::sort(items.begin(), items.end(),
              [](const n1paths::GameEntry& a, const n1paths::GameEntry& b) {
                  return a.label < b.label;
              });
    result.items.swap(items);
    result.success = true;
    return result;
}

// Enumerate regular file basenames in `dir` (e.g. ux0:data/PiJava/state) in a
// single sceIoDread pass so page switches do zero per-row POSIX stat() calls.
inline bool scan_regular_basenames(const std::string& dir, std::unordered_set<std::string>& out) {
    out.clear();
    const SceUID fd = sceIoDopen(dir.c_str());
    if (fd < 0) return false;
    detail::Directory directory(fd);
    std::unordered_set<std::string> found;
    for (;;) {
        SceIoDirent entry{};
        const int status = sceIoDread(fd, &entry);
        if (status < 0) return false;
        if (status == 0) break;
        const char* const name_end = std::find(
            entry.d_name, entry.d_name + sizeof(entry.d_name), '\0');
        if (name_end == entry.d_name + sizeof(entry.d_name)) return false;
        const std::string name(static_cast<const char*>(entry.d_name), name_end);
        if (name.empty() || name == "." || name == "..") continue;
        if (SCE_S_ISDIR(entry.d_stat.st_mode)) continue;
        if (!SCE_S_ISREG(entry.d_stat.st_mode)) {
            struct stat st{};
            const std::string full = dir + "/" + name;
            if (::stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        }
        found.insert(name);
    }
    if (directory.close() < 0) return false;
    out.swap(found);
    return true;
}

} // namespace vita_game_scan
