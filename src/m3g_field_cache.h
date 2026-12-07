#ifndef J2ME_M3G_FIELD_CACHE_H
#define J2ME_M3G_FIELD_CACHE_H
// Type-free metadata cache for the M3G bridge: it stores no Java roots, is not
// serialized, never outlives a VM, and every hit re-validates its own pointer.
#include <cstddef>
#include <cstdint>
namespace m3g_field_cache {
inline constexpr std::size_t Buckets = 256;
struct Entry {
    const void* owner = nullptr;
    const void* name = nullptr;
    const void* desc = nullptr;
    void* field = nullptr;
    int field_owner = -1;
};
inline Entry table[Buckets];
inline std::uint64_t hits = 0, misses = 0, rejects = 0, stores = 0, bypass = 0;
inline bool reference = false;
inline std::size_t bucket(const void* owner, const void* name, const void* desc) noexcept {
    std::uintptr_t h = reinterpret_cast<std::uintptr_t>(owner);
    h ^= reinterpret_cast<std::uintptr_t>(name) * std::uintptr_t(1099511628211u);
    h ^= reinterpret_cast<std::uintptr_t>(desc) * std::uintptr_t(0x9e3779b1u);
    return std::size_t((h ^ (h >> 16)) & (Buckets - 1));
}
inline void clear() noexcept {
    for (auto& entry : table) entry = Entry{};
}
}
#endif
