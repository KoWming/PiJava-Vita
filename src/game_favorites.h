#pragma once

#include "host_menu_settings.h"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace game_favorites {

constexpr size_t max_file = 8u * 1024u * 1024u;
constexpr size_t max_path_bytes = 4096u;

inline std::string hex(const std::string& raw) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(raw.size() * 2);
    for (unsigned char c : raw) {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 15u]);
    }
    return out;
}

inline bool unhex(const std::string& text, std::string& out) {
    out.clear();
    if ((text.size() & 1u) != 0 || text.size() > max_path_bytes * 2) return false;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    out.reserve(text.size() / 2);
    for (size_t i = 0; i < text.size(); i += 2) {
        const int hi = nibble(text[i]), lo = nibble(text[i + 1]);
        if (hi < 0 || lo < 0) {
            out.clear();
            return false;
        }
        const char ch = char((hi << 4) | lo);
        if (ch == '\0') {
            out.clear();
            return false;
        }
        out.push_back(ch);
    }
    return true;
}

struct Store {
    std::set<std::string> paths;
    bool writable = false;

    bool contains(const std::string& path) const {
        return paths.find(path) != paths.end();
    }

    bool load(const std::string& file) {
        paths.clear();
        writable = false;
        errno = 0;
        std::ifstream in(file, std::ios::binary);
        if (!in.is_open()) {
            if (errno != ENOENT) return false;
            errno = 0;
            in.open(file + ".previous", std::ios::binary);
            if (!in.is_open()) {
                writable = (errno == ENOENT);
                return writable;
            }
        }
        std::string data;
        char chunk[4096];
        while (in.read(chunk, sizeof(chunk)) || in.gcount() > 0) {
            const std::streamsize got = in.gcount();
            if (got < 0 || size_t(got) > max_file - data.size()) return false;
            data.append(chunk, size_t(got));
            if (in.eof()) break;
        }
        if (in.fail() && !in.eof()) return false;
        if (data.empty() || data.back() != '\n') return false;
        std::istringstream stream(data);
        std::string header;
        if (!std::getline(stream, header) || header != "J2ME_FAVORITES 1") return false;
        std::set<std::string> loaded;
        for (std::string line; std::getline(stream, line);) {
            if (line.empty()) return false;
            std::string path;
            if (!unhex(line, path) || path.empty()) return false;
            if (!loaded.insert(std::move(path)).second) return false;
        }
        paths.swap(loaded);
        writable = true;
        return true;
    }

    bool set(const std::string& file, const std::string& path, bool favorite) {
        if (!writable || path.empty() || path.size() > max_path_bytes ||
            path.find('\0') != std::string::npos) {
            return false;
        }
        std::set<std::string> next = paths;
        if (favorite) next.insert(path);
        else next.erase(path);
        std::string record = "J2ME_FAVORITES 1\n";
        for (const auto& item : next) {
            record += hex(item);
            record.push_back('\n');
        }
        if (!host_menu::save_record(file, record)) return false;
        paths.swap(next);
        return true;
    }

    template <class Entry>
    std::vector<Entry> order(const std::vector<Entry>& catalog) const {
        std::vector<Entry> out;
        out.reserve(catalog.size());
        for (const auto& item : catalog) {
            if (contains(item.path)) out.push_back(item);
        }
        return out;
    }
};

} // namespace game_favorites
