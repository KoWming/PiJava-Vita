#pragma once
// Per-game play history for the launcher list (display + "recent"/"playtime"
// sort orders). Never part of a Java save, never read by the VM.
//
// Format (one record per line, bounded):
//   J2ME_STATS 1
//   <hex(jar file name)>\t<elapsed_ms>\t<last_utc_seconds>
//
// The file is written atomically through a .tmp sibling. A malformed or
// oversized file is ignored as a whole (the launcher then shows 0m / 尚未游玩)
// and is never partially trusted.
#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <map>
#include <string>
#include <vector>
#if !defined(_WIN32)
#include <unistd.h>
#endif

#if defined(__vita__)
#include <psp2/rtc.h>
#endif

namespace menu_stats {

inline constexpr size_t max_records = 4096;
inline constexpr size_t max_file_bytes = 128u * 1024u;
inline constexpr int64_t max_elapsed_ms = int64_t(1000) * 60 * 60 * 24 * 3650;

struct Entry {
    int64_t elapsed_ms = 0;
    int64_t last_utc = 0;
};

// A timestamp is only trusted inside this window; anything else means the
// platform clock is unset (Vita reports uptime from std::time, which used to
// render as 1970-01-01) and must not be shown as a date.
inline constexpr int64_t min_valid_utc = 1577836800LL;   // 2020-01-01T00:00:00Z
inline constexpr int64_t max_valid_utc = 4102444800LL;   // 2100-01-01T00:00:00Z

inline bool valid_utc(int64_t value) {
    return value >= min_valid_utc && value <= max_valid_utc;
}

inline int64_t now_utc() {
#if defined(__vita__)
    // VitaSDK's std::time() is not the wall clock; SceRtc counts microseconds
    // since 0001-01-01T00:00:00Z.
    SceRtcTick tick{};
    if (sceRtcGetCurrentTick(&tick) < 0 || tick.tick == 0) return 0;
    const int64_t unix_seconds = int64_t(tick.tick / 1000000ull) - 62135596800LL;
    return valid_utc(unix_seconds) ? unix_seconds : 0;
#else
    const std::time_t value = std::time(nullptr);
    const int64_t seconds = value > 0 ? int64_t(value) : 0;
    return valid_utc(seconds) ? seconds : 0;
#endif
}

inline std::string hex_encode(const std::string& text) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(text.size() * 2);
    for (unsigned char ch : text) {
        out.push_back(digits[ch >> 4]);
        out.push_back(digits[ch & 0x0f]);
    }
    return out;
}

inline bool hex_decode(const std::string& text, std::string& out) {
    if (text.size() % 2 || text.empty() || text.size() > 512) return false;
    out.clear();
    out.reserve(text.size() / 2);
    const auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    for (size_t i = 0; i < text.size(); i += 2) {
        const int hi = nibble(text[i]), lo = nibble(text[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(char((hi << 4) | lo));
    }
    return true;
}

// Decimal digits only; saturates instead of overflowing.
inline bool parse_u64(const std::string& text, uint64_t& out) {
    if (text.empty() || text.size() > 19) return false;
    uint64_t value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        const uint64_t digit = uint64_t(c - '0');
        if (value > (UINT64_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    out = value;
    return true;
}

struct Store {
    std::map<std::string, Entry> entries;  // key: jar file name
    bool loaded = false;
    bool dirty = false;

    const Entry* find(const std::string& key) const {
        const auto it = entries.find(key);
        return it == entries.end() ? nullptr : &it->second;
    }
    Entry get(const std::string& key) const {
        const Entry* entry = find(key);
        return entry ? *entry : Entry{};
    }
    Entry& touch(const std::string& key) {
        Entry& entry = entries[key];
        return entry;
    }
    // Starts a session; a second begin() without end() keeps the earlier start.
    void begin(const std::string& key, int64_t started_utc) {
        if (key.empty()) return;
        Entry& entry = touch(key);
        if (started_utc > 0) entry.last_utc = started_utc;
        dirty = true;
    }
    // Ends a session; a negative delta (clock moved back) counts as zero.
    void end(const std::string& key, int64_t ended_utc) {
        if (key.empty()) return;
        const auto it = entries.find(key);
        if (it == entries.end()) return;
        if (ended_utc > 0) it->second.last_utc = ended_utc;
        dirty = true;
    }
    void add(const std::string& key, int64_t elapsed_ms, int64_t ended_utc) {
        if (key.empty() || elapsed_ms < 0) return;
        Entry& entry = touch(key);
        entry.elapsed_ms += elapsed_ms;
        if (entry.elapsed_ms > max_elapsed_ms) entry.elapsed_ms = max_elapsed_ms;
        if (ended_utc > 0) entry.last_utc = ended_utc;
        dirty = true;
    }
    bool load(const std::string& path) {
        loaded = true;
        entries.clear();
        dirty = false;
        std::FILE* file = std::fopen(path.c_str(), "rb");
        if (!file) file = std::fopen((path + ".previous").c_str(), "rb");
        if (!file) return false;
        std::string text;
        text.resize(max_file_bytes + 1);
        const size_t got = std::fread(&text[0], 1, text.size(), file);
        const bool failed = std::ferror(file) != 0;
        std::fclose(file);
        if (failed || got > max_file_bytes) return false;
        text.resize(got);
        const std::string header = "J2ME_STATS 1\n";
        if (text.compare(0, header.size(), header) != 0) return false;
        size_t pos = header.size();
        size_t count = 0;
        while (pos < text.size()) {
            const size_t end = text.find('\n', pos);
            if (end == std::string::npos) return false;  // truncated final record
            const std::string line = text.substr(pos, end - pos);
            pos = end + 1;
            if (line.empty()) continue;
            if (++count > max_records) return false;
            const size_t tab1 = line.find('\t');
            const size_t tab2 = tab1 == std::string::npos ? std::string::npos : line.find('\t', tab1 + 1);
            if (tab1 == std::string::npos || tab2 == std::string::npos) return false;
            std::string key;
            uint64_t elapsed = 0, last = 0;
            if (!hex_decode(line.substr(0, tab1), key)) return false;
            if (!parse_u64(line.substr(tab1 + 1, tab2 - tab1 - 1), elapsed)) return false;
            if (!parse_u64(line.substr(tab2 + 1), last)) return false;
            if (key.empty() || key.find('/') != std::string::npos || key.find('\\') != std::string::npos) return false;
            Entry entry;
            entry.elapsed_ms = int64_t(std::min<uint64_t>(elapsed, uint64_t(max_elapsed_ms)));
            const int64_t stamp = int64_t(std::min<uint64_t>(last, uint64_t(INT64_MAX / 2)));
            // Old builds stored the platform's uptime seconds here; drop those
            // instead of rendering a 1970 date, but keep the play duration.
            entry.last_utc = valid_utc(stamp) ? stamp : 0;
            entries[key] = entry;
        }
        return true;
    }
    bool save(const std::string& path) {
        if (path.empty() || path.find('\0') != std::string::npos) return false;
        std::string text = "J2ME_STATS 1\n";
        for (const auto& item : entries) {
            text += hex_encode(item.first);
            text += '\t';
            text += std::to_string(uint64_t(std::max<int64_t>(0, item.second.elapsed_ms)));
            text += '\t';
            text += std::to_string(uint64_t(std::max<int64_t>(0, item.second.last_utc)));
            text += '\n';
            if (text.size() > max_file_bytes) return false;
        }
        const std::string temporary = path + ".tmp";
        std::FILE* file = std::fopen(temporary.c_str(), "wb");
        if (!file) return false;
        const bool written = std::fwrite(text.data(), 1, text.size(), file) == text.size();
        const bool flushed = std::fflush(file) == 0;
        bool synced = flushed;
#if !defined(_WIN32)
        if (synced) {
            const int fd = fileno(file);
            if (fd < 0 || (fsync(fd) != 0 && errno != EINVAL && errno != ENOSYS && errno != EROFS))
                synced = false;
        }
#endif
        const bool closed = std::fclose(file) == 0;
        if (!written || !flushed || !synced || !closed) {
            std::remove(temporary.c_str());
            return false;
        }
        if (std::rename(temporary.c_str(), path.c_str()) != 0) {
            const std::string previous = path + ".previous";
            std::remove(previous.c_str());
            const bool backed = std::rename(path.c_str(), previous.c_str()) == 0;
            if (std::rename(temporary.c_str(), path.c_str()) != 0) {
                if (backed) (void)std::rename(previous.c_str(), path.c_str());
                std::remove(temporary.c_str());
                return false;
            }
            if (backed) std::remove(previous.c_str());
        }
        dirty = false;
        return true;
    }
};

// "1h 19m" / "4m" / "<1m" / "0m" - matches the upstream list column shape.
inline std::string duration_label(int64_t elapsed_ms) {
    if (elapsed_ms <= 0) return "0m";
    const int64_t minutes = elapsed_ms / 60000;
    if (minutes <= 0) return "<1m";
    if (minutes < 60) return std::to_string(minutes) + "m";
    const int64_t hours = minutes / 60;
    const int64_t rest = minutes % 60;
    return std::to_string(hours) + "h " + std::to_string(rest) + "m";
}

// "2026-11-29 12:54" in local time; "尚未游玩" when never played.
inline std::string recent_label(int64_t last_utc) {
    if (!valid_utc(last_utc)) return "尚未游玩";
    const std::time_t value = std::time_t(last_utc);
    std::tm parts{};
#if defined(_WIN32)
    if (localtime_s(&parts, &value) != 0) return "尚未游玩";
#elif defined(__vita__)
    if (!localtime_r(&value, &parts)) return "尚未游玩";
#else
    if (!localtime_r(&value, &parts)) return "尚未游玩";
#endif
    char buffer[32];
    const int written = std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d",
                                      parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday,
                                      parts.tm_hour, parts.tm_min);
    if (written <= 0 || size_t(written) >= sizeof(buffer)) return "尚未游玩";
    return std::string(buffer, size_t(written));
}

}  // namespace menu_stats
