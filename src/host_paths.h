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
} // namespace j2me_paths

#endif
