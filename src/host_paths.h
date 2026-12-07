#ifndef J2ME_HOST_PATHS_H
#define J2ME_HOST_PATHS_H
// Every host-visible path in one place. The Switch layout keeps sdmc:/switch/j2me
// so existing installations do not move; the Vita layout lives under
// ux0:data/PiJava, and its read-only assets come from the VPK mount app0:.
//
// Only paths the VM itself needs (class library, fonts, RMS, instant state) are
// listed here. Host-only diagnostics and menu configuration stay in the host
// layer, which owns their location.
#include "host_platform.h"
#include <string>
#if defined(J2ME_HOST_VITA)
#if defined(__vita__)
#include <psp2/io/dirent.h>
#endif
#include <sys/stat.h>
#include <unordered_set>
#endif

namespace j2me_paths {
#if defined(J2ME_HOST_VITA)
inline constexpr const char* root = "ux0:data/PiJava";
inline constexpr const char* asset_prefix = "app0:";
#elif defined(J2ME_HOST_SWITCH)
inline constexpr const char* root = "sdmc:/switch/j2me";
inline constexpr const char* asset_prefix = "romfs:/";
#else
// Desktop development runs from the source tree; the caller may override the
// RMS directory through J2ME_RMS_DIR as before.
inline constexpr const char* root = ".";
inline constexpr const char* asset_prefix = "romfs:/";
#endif

inline std::string join(const std::string& sub) { return std::string(root) + "/" + sub; }
inline std::string asset(const std::string& sub) { return std::string(asset_prefix) + sub; }

#if defined(J2ME_HOST_VITA)
namespace detail {
struct RootIndex {
    bool attempted = false;
    bool ok = false;
    std::unordered_set<std::string> names;
};
inline RootIndex& root_index() {
    static RootIndex idx;
    return idx;
}
inline std::string ascii_lower(const char* s) {
    std::string out;
    if (!s) return out;
    for (; *s; ++s) {
        const unsigned char c = static_cast<unsigned char>(*s);
        out.push_back(c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : char(c));
    }
    return out;
}
} // namespace detail

// Single-pass directory scan of ux0:data/PiJava so ~48 boot marker probes
// avoid sequential cold ux0: stat() syscalls when markers are absent.
// Any entry found in the scan still runs ::stat() to preserve exact semantics.
inline void refresh_root_entries() {
    auto& idx = detail::root_index();
    idx.attempted = true;
    idx.ok = false;
    idx.names.clear();
#if defined(__vita__)
    const SceUID dfd = sceIoDopen(root);
    if (dfd < 0) return;
    SceIoDirent entry{};
    while (true) {
        entry.d_name[0] = '\0';
        const int got = sceIoDread(dfd, &entry);
        if (got <= 0) {
            if (got == 0) idx.ok = true;
            break;
        }
        if (entry.d_name[0] == '\0') continue;
        idx.names.insert(detail::ascii_lower(entry.d_name));
    }
    (void)sceIoDclose(dfd);
#endif
}

inline int root_entry_stat(const char* name, struct stat* out = nullptr) {
    if (!name || !*name) return -1;
    auto& idx = detail::root_index();
    if (!idx.attempted) refresh_root_entries();
    if (idx.ok && idx.names.find(detail::ascii_lower(name)) == idx.names.end()) return -1;
    struct stat local{};
    return ::stat(join(name).c_str(), out ? out : &local);
}
#endif
} // namespace j2me_paths

#endif
