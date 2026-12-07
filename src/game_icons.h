#pragma once
// Bounded launcher-icon extraction for the game list: a JAR may declare a
// MIDlet-Icon (or ship icon.png); we inflate that one bounded member, decode it
// through an injected decoder, and scale it to a fixed 40x40 RGBA tile.
//
// Nothing here is reachable from the VM: this is a cold-path UI cache that reads
// only the launcher's own JAR files, never the boot classpath, never a save.
#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>
#if !defined(_WIN32)
#include <unistd.h>
#endif

#include "game_names.h"

namespace game_icons {

extern "C" int puff(unsigned char* dest, unsigned long* destlen, const unsigned char* source, unsigned long* sourcelen);
using Inflater = bool (*)(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_len);

inline constexpr int side = 40;
inline constexpr size_t max_entries = 2048;
inline constexpr size_t max_live_bytes = 16u * 1024u * 1024u;
inline constexpr size_t max_cache_file_bytes = 24u * 1024u * 1024u;
inline constexpr size_t max_member_bytes = 512u * 1024u;
inline constexpr size_t max_central_bytes = 1024u * 1024u;
inline constexpr size_t max_entries_in_zip = 8192;

struct Icon {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;  // side * side * 4, premultiplied alpha
};
using Ptr = std::shared_ptr<const Icon>;

inline uint32_t crc32_of(const uint8_t* data, size_t size) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t value = i;
            for (int bit = 0; bit < 8; ++bit) value = (value & 1u) ? (0xedb88320u ^ (value >> 1)) : (value >> 1);
            table[i] = value;
        }
        ready = true;
    }
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < size; ++i) crc = table[(crc ^ data[i]) & 0xffu] ^ (crc >> 8);
    return crc ^ 0xffffffffu;
}

inline uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }
inline uint32_t rd32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline void wr16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(uint8_t(v & 0xffu));
    out.push_back(uint8_t((v >> 8) & 0xffu));
}
inline void wr32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(uint8_t(v & 0xffu));
    out.push_back(uint8_t((v >> 8) & 0xffu));
    out.push_back(uint8_t((v >> 16) & 0xffu));
    out.push_back(uint8_t((v >> 24) & 0xffu));
}

inline bool inflate_deflate_raw(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_len, Inflater fast_inf = nullptr) {
    if (dst_len == 0) return src_len == 0;
    if (fast_inf && fast_inf(src, src_len, dst, dst_len)) return true;
    unsigned long dest = dst_len, source = src_len;
    return puff(dst, &dest, src, &source) == 0 && dest == dst_len;
}

inline bool read_whole(const std::string& path, size_t max_bytes, std::vector<uint8_t>& out) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return false;
    bool ok = std::fseek(file, 0, SEEK_END) == 0;
    const long size = ok ? std::ftell(file) : -1;
    ok = ok && size >= 0 && size_t(size) <= max_bytes;
    if (ok) {
        out.resize(size_t(size));
        ok = std::fseek(file, 0, SEEK_SET) == 0;
        ok = ok && (out.empty() || std::fread(out.data(), 1, out.size(), file) == out.size());
    }
    std::fclose(file);
    if (!ok) out.clear();
    return ok;
}

// Resolves "MIDlet-Icon" (forward slashes, no traversal) from a manifest map.
inline std::string icon_declaration(const std::map<std::string, std::string>& props) {
    const char* keys[] = {"MIDlet-Icon", "MIDlet-1", "Icon"};
    for (const char* key : keys) {
        const auto it = props.find(key);
        if (it == props.end()) continue;
        std::string value = game_names::trim(it->second);
        if (key[6] == '1') {  // MIDlet-1 = "name, icon, class"
            const size_t first = value.find(',');
            if (first == std::string::npos) continue;
            const size_t second = value.find(',', first + 1);
            value = game_names::trim(value.substr(first + 1, second == std::string::npos ? std::string::npos : second - first - 1));
        }
        while (!value.empty() && (value.front() == '/' || value.front() == '\\')) value.erase(value.begin());
        if (value.empty() || value.size() > 200) continue;
        if (value.find("..") != std::string::npos) continue;
        for (char& ch : value) if (ch == '\\') ch = '/';
        const std::string lower = [&] {
            std::string out;
            for (char ch : value) out.push_back(char(std::tolower(static_cast<unsigned char>(ch))));
            return out;
        }();
        if (lower.size() < 4 || lower.compare(lower.size() - 4, 4, ".png") != 0) continue;
        return value;
    }
    return std::string();
}

// Extracts one stored/deflated member. Bounded in both compressed and expanded size.
inline bool entry_bytes(const std::string& path, const std::string& member, std::vector<uint8_t>& out, std::string* why = nullptr) {
    auto fail = [&](const char* stage) { if (why) *why = stage; return false; };
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) return fail("open");
    bool ok = std::fseek(file, 0, SEEK_END) == 0;
    const long end = ok ? std::ftell(file) : -1;
    ok = ok && end > 22;
    if (!ok) { std::fclose(file); return fail("size"); }
    const size_t tail = size_t(std::min<long>(end, 66 * 1024));
    std::vector<uint8_t> buffer(tail);
    ok = std::fseek(file, end - long(tail), SEEK_SET) == 0;
    ok = ok && std::fread(buffer.data(), 1, buffer.size(), file) == buffer.size();
    size_t eocd = std::string::npos;
    for (size_t i = buffer.size() >= 22 ? buffer.size() - 22 : 0; ok; --i) {
        if (rd32(&buffer[i]) == 0x06054b50u) { eocd = i; break; }
        if (i == 0) break;
    }
    if (eocd == std::string::npos) { std::fclose(file); return fail("eocd"); }
    const uint16_t count = rd16(&buffer[eocd + 10]);
    const uint32_t cd_size = rd32(&buffer[eocd + 12]);
    const uint32_t cd_off = rd32(&buffer[eocd + 16]);
    if (count == 0 || count > max_entries_in_zip || cd_size > max_central_bytes || cd_off > uint32_t(end)) {
        std::fclose(file);
        return fail("limits");
    }
    std::vector<uint8_t> central(cd_size);
    ok = std::fseek(file, long(cd_off), SEEK_SET) == 0;
    ok = ok && (central.empty() || std::fread(central.data(), 1, central.size(), file) == central.size());
    if (!ok) { std::fclose(file); return fail("central-read"); }
    size_t pos = 0;
    bool found = false;
    uint16_t method = 0;
    uint32_t comp_size = 0, raw_size = 0, local_off = 0, expect_crc = 0;
    for (uint16_t i = 0; i < count && ok; ++i) {
        if (pos + 46 > central.size() || rd32(&central[pos]) != 0x02014b50u) { ok = false; break; }
        const uint16_t name_len = rd16(&central[pos + 28]);
        const uint16_t extra_len = rd16(&central[pos + 30]);
        const uint16_t comment_len = rd16(&central[pos + 32]);
        if (pos + 46 + name_len + extra_len + comment_len > central.size()) { ok = false; break; }
        const std::string name(reinterpret_cast<const char*>(&central[pos + 46]), name_len);
        if (name == member) {
            found = true;
            method = rd16(&central[pos + 10]);
            expect_crc = rd32(&central[pos + 16]);
            comp_size = rd32(&central[pos + 20]);
            raw_size = rd32(&central[pos + 24]);
            local_off = rd32(&central[pos + 42]);
            break;
        }
        pos += 46 + name_len + extra_len + comment_len;
    }
    if (!found) { std::fclose(file); return fail("no-entry"); }
    if (comp_size == 0 || comp_size > max_member_bytes || raw_size == 0 || raw_size > max_member_bytes) {
        std::fclose(file);
        return fail("entry-size");
    }
    std::vector<uint8_t> header(30);
    ok = std::fseek(file, long(local_off), SEEK_SET) == 0;
    ok = ok && std::fread(header.data(), 1, header.size(), file) == header.size();
    ok = ok && rd32(&header[0]) == 0x04034b50u;
    const size_t data_at = size_t(local_off) + 30 + rd16(&header[26]) + rd16(&header[28]);
    std::vector<uint8_t> raw(comp_size);
    ok = ok && std::fseek(file, long(data_at), SEEK_SET) == 0;
    ok = ok && std::fread(raw.data(), 1, raw.size(), file) == raw.size();
    std::fclose(file);
    if (!ok) return false;
    if (method == 0) {
        out = std::move(raw);
    } else if (method == 8) {
        out.assign(raw_size, 0);
        unsigned long dest = raw_size, source = comp_size;
        if (puff(out.data(), &dest, raw.data(), &source) != 0 || dest != raw_size) { out.clear(); return false; }
    } else {
        return false;
    }
    if (crc32_of(out.data(), out.size()) != expect_crc) { out.clear(); return false; }
    return true;
}

// Single-open, single-central-directory-read JAR icon + manifest extractor.
// Cuts 3 file opens + 3 central-directory reads per JAR down to 1 open + 1 CD scan.
inline bool extract_jar_icon_and_manifest(
    const std::string& path,
    std::vector<uint8_t>& icon_out,
    std::string* manifest_out,
    uint64_t* jar_size_out,
    std::string& error_out,
    Inflater fast_inf = nullptr) {
    icon_out.clear();
    if (manifest_out) manifest_out->clear();
    if (jar_size_out) *jar_size_out = uint64_t(-1);
    error_out.clear();

    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) { error_out = "manifest"; return false; }
    if (std::fseek(file, 0, SEEK_END) != 0) { std::fclose(file); error_out = "manifest"; return false; }
    const long end = std::ftell(file);
    if (end >= 0 && jar_size_out) *jar_size_out = uint64_t(end);
    if (end <= 22) { std::fclose(file); error_out = "manifest"; return false; }

    const size_t tail_len = size_t(std::min<long>(end, 66 * 1024));
    std::vector<uint8_t> tail(tail_len);
    if (std::fseek(file, end - long(tail_len), SEEK_SET) != 0 ||
        std::fread(tail.data(), 1, tail.size(), file) != tail.size()) {
        std::fclose(file); error_out = "manifest"; return false;
    }
    size_t eocd = std::string::npos;
    size_t fallback_eocd = std::string::npos;
    for (size_t i = tail.size() - 22;; --i) {
        if (rd32(&tail[i]) == 0x06054b50u) {
            const uint32_t cand_cd_size = rd32(&tail[i + 12]);
            const uint32_t cand_cd_off = rd32(&tail[i + 16]);
            const uint16_t cand_clen = rd16(&tail[i + 20]);
            const uint64_t abs_eocd = uint64_t(end - long(tail_len)) + uint64_t(i);
            if (cand_cd_off != 0xffffffffu && uint64_t(cand_cd_off) + cand_cd_size <= uint64_t(end)) {
                if (fallback_eocd == std::string::npos) fallback_eocd = i;
                if (uint64_t(cand_cd_off) + cand_cd_size == abs_eocd &&
                    abs_eocd + 22u + cand_clen == uint64_t(end)) {
                    eocd = i;
                    break;
                }
            }
        }
        if (i == 0) break;
    }
    if (eocd == std::string::npos) eocd = fallback_eocd;
    if (eocd == std::string::npos) { std::fclose(file); error_out = "manifest"; return false; }
    const uint16_t count = rd16(&tail[eocd + 10]);
    const uint32_t cd_size = rd32(&tail[eocd + 12]);
    const uint32_t cd_off = rd32(&tail[eocd + 16]);
    if (cd_off == 0xffffffffu || uint64_t(cd_off) + cd_size > uint64_t(end) || cd_size > (16u << 20)) {
        std::fclose(file); error_out = "manifest"; return false;
    }

    std::vector<uint8_t> central;
    const uint8_t* cd_ptr = nullptr;
    const long tail_start = end - long(tail_len);
    if (int64_t(cd_off) >= tail_start && uint64_t(cd_off) + cd_size <= uint64_t(end)) {
        // Reuse the already-read 66 KiB tail buffer with ZERO extra seek/read!
        cd_ptr = tail.data() + size_t(int64_t(cd_off) - tail_start);
    } else {
        central.resize(cd_size);
        if (std::fseek(file, long(cd_off), SEEK_SET) != 0 ||
            (!central.empty() && std::fread(central.data(), 1, central.size(), file) != central.size())) {
            std::fclose(file); error_out = "manifest"; return false;
        }
        cd_ptr = central.data();
    }

    auto norm_trim = [](const char*& p, size_t& n) {
        while (n > 0 && (*p == '/' || *p == '\\')) { ++p; --n; }
    };
    auto eq_norm_exact = [&](const char* raw, size_t rlen, const char* pat, size_t plen) -> bool {
        norm_trim(raw, rlen);
        if (rlen != plen) return false;
        for (size_t k = 0; k < plen; ++k) {
            const char c = (raw[k] == '\\') ? '/' : raw[k];
            if (c != pat[k]) return false;
        }
        return true;
    };
    auto eq_norm_ci = [&](const char* raw, size_t rlen, const char* pat, size_t plen) -> bool {
        norm_trim(raw, rlen);
        if (rlen != plen) return false;
        for (size_t k = 0; k < plen; ++k) {
            char a = (raw[k] == '\\') ? '/' : raw[k];
            char b = (pat[k] == '\\') ? '/' : pat[k];
            if (a >= 'A' && a <= 'Z') a = char(a + 32);
            if (b >= 'A' && b <= 'Z') b = char(b + 32);
            if (a != b) return false;
        }
        return true;
    };

    // Pass 1 over in-memory Central Directory: locate MANIFEST.MF and fallback icons.
    size_t manifest_pos = std::string::npos;
    size_t exact_icon_pos = std::string::npos;
    size_t ci_icon_pos = std::string::npos;
    size_t alt_icon_pos = std::string::npos;
    size_t pos = 0;
    size_t entries_seen = 0;
    while (pos + 46 <= cd_size && rd32(cd_ptr + pos) == 0x02014b50u) {
        const size_t nlen = rd16(cd_ptr + pos + 28);
        const size_t elen = rd16(cd_ptr + pos + 30);
        const size_t clen = rd16(cd_ptr + pos + 32);
        if (pos + 46 + nlen + elen + clen > cd_size) break;
        const char* nm = reinterpret_cast<const char*>(cd_ptr + pos + 46);
        if (manifest_pos == std::string::npos && eq_norm_ci(nm, nlen, "meta-inf/manifest.mf", 20)) {
            manifest_pos = pos;
        }
        if (exact_icon_pos == std::string::npos && eq_norm_exact(nm, nlen, "icon.png", 8)) {
            exact_icon_pos = pos;
        } else if (ci_icon_pos == std::string::npos && eq_norm_ci(nm, nlen, "icon.png", 8)) {
            ci_icon_pos = pos;
        } else if (alt_icon_pos == std::string::npos &&
                   (eq_norm_ci(nm, nlen, "i.png", 5) || eq_norm_ci(nm, nlen, "logo.png", 8))) {
            alt_icon_pos = pos;
        }
        pos += 46 + nlen + elen + clen;
        ++entries_seen;
    }
    const size_t fallback_icon_pos = exact_icon_pos != std::string::npos ? exact_icon_pos
        : (ci_icon_pos != std::string::npos ? ci_icon_pos : alt_icon_pos);

    std::string manifest;
    if (manifest_pos != std::string::npos) {
        if ((rd16(cd_ptr + manifest_pos + 8) & 1u) != 0) {
            std::fclose(file); error_out = "manifest"; return false;
        }
        const uint16_t mf_method = rd16(cd_ptr + manifest_pos + 10);
        const uint32_t mf_csize = rd32(cd_ptr + manifest_pos + 20);
        const uint32_t mf_usize = rd32(cd_ptr + manifest_pos + 24);
        const uint32_t mf_lofs = rd32(cd_ptr + manifest_pos + 42);
        if (mf_usize > (1u << 20) || mf_csize > (1u << 20) || uint64_t(mf_lofs) + 30 > uint64_t(end)) {
            std::fclose(file); error_out = "manifest"; return false;
        }
        uint8_t local_hdr[30];
        if (std::fseek(file, long(mf_lofs), SEEK_SET) != 0 ||
            std::fread(local_hdr, 1, 30, file) != 30 ||
            rd32(local_hdr) != 0x04034b50u) {
            std::fclose(file); error_out = "manifest"; return false;
        }
        const uint64_t mf_data = uint64_t(mf_lofs) + 30u + rd16(local_hdr + 26) + rd16(local_hdr + 28);
        if (mf_data + mf_csize > uint64_t(end)) {
            std::fclose(file); error_out = "manifest"; return false;
        }
        std::vector<uint8_t> mf_comp(mf_csize ? mf_csize : 1u);
        if (std::fseek(file, long(mf_data), SEEK_SET) != 0 ||
            (mf_csize && std::fread(mf_comp.data(), 1, mf_csize, file) != mf_csize)) {
            std::fclose(file); error_out = "manifest"; return false;
        }
        if (mf_method == 0) {
            manifest.assign(reinterpret_cast<const char*>(mf_comp.data()), mf_csize);
        } else if (mf_method == 8) {
            if (mf_usize == 0) {
                manifest.clear();
            } else {
                std::vector<uint8_t> mf_raw(mf_usize);
                if (fast_inf && fast_inf(mf_comp.data(), mf_csize, mf_raw.data(), mf_usize)) {
                    manifest.assign(reinterpret_cast<const char*>(mf_raw.data()), mf_usize);
                } else {
                    unsigned long dest = mf_usize, source = mf_csize;
                    if (puff(mf_raw.data(), &dest, mf_comp.data(), &source) != 0 || dest > mf_usize) {
                        std::fclose(file); error_out = "manifest"; return false;
                    }
                    manifest.assign(reinterpret_cast<const char*>(mf_raw.data()), dest);
                }
            }
        } else {
            std::fclose(file); error_out = "manifest"; return false;
        }
        if (manifest_out) *manifest_out = manifest;
    } else if (fallback_icon_pos == std::string::npos) {
        std::fclose(file); error_out = "manifest"; return false;
    }

    // Enforce the same ZIP limits as entry_bytes() for member extraction.
    if (count == 0 || count > max_entries_in_zip || cd_size > max_central_bytes) {
        std::fclose(file);
        error_out = "member(:limits,icon.png:limits)";
        return false;
    }

    auto read_member_at = [&](size_t entry_pos, std::vector<uint8_t>& out, std::string& why) -> bool {
        if (entry_pos == std::string::npos) { why = "no-entry"; return false; }
        const uint16_t method = rd16(cd_ptr + entry_pos + 10);
        const uint32_t expect_crc = rd32(cd_ptr + entry_pos + 16);
        const uint32_t comp_size = rd32(cd_ptr + entry_pos + 20);
        const uint32_t raw_size = rd32(cd_ptr + entry_pos + 24);
        const uint32_t local_off = rd32(cd_ptr + entry_pos + 42);
        if (comp_size == 0 || comp_size > max_member_bytes || raw_size == 0 || raw_size > max_member_bytes) {
            why = "entry-size";
            return false;
        }
        if (uint64_t(local_off) + 30u > uint64_t(end)) return false;
        uint8_t hdr[30];
        if (std::fseek(file, long(local_off), SEEK_SET) != 0 ||
            std::fread(hdr, 1, 30, file) != 30 ||
            rd32(hdr) != 0x04034b50u) {
            return false;
        }
        const uint64_t data_at = uint64_t(local_off) + 30u + rd16(hdr + 26) + rd16(hdr + 28);
        if (data_at + comp_size > uint64_t(end)) return false;
        std::vector<uint8_t> raw(comp_size);
        if (std::fseek(file, long(data_at), SEEK_SET) != 0 ||
            std::fread(raw.data(), 1, raw.size(), file) != raw.size()) {
            return false;
        }
        if (method == 0) {
            out = std::move(raw);
        } else if (method == 8) {
            out.assign(raw_size, 0);
            if (!inflate_deflate_raw(raw.data(), comp_size, out.data(), raw_size, fast_inf)) {
                out.clear();
                return false;
            }
        } else {
            return false;
        }
        if (crc32_of(out.data(), out.size()) != expect_crc) {
            out.clear();
            return false;
        }
        return true;
    };

    const auto props = game_names::parse_manifest(manifest);
    const std::string declared = icon_declaration(props);
    std::string first_why, second_why;
    size_t decl_pos = std::string::npos;
    bool got = false;
    if (!declared.empty()) {
        if (declared == "icon.png" && exact_icon_pos != std::string::npos) {
            decl_pos = exact_icon_pos;
        } else {
            size_t decl_ci_pos = std::string::npos;
            size_t p = 0;
            for (uint16_t i = 0; i < count; ++i) {
                if (p + 46 > cd_size || rd32(cd_ptr + p) != 0x02014b50u) break;
                const uint16_t nlen = rd16(cd_ptr + p + 28);
                const uint16_t elen = rd16(cd_ptr + p + 30);
                const uint16_t clen = rd16(cd_ptr + p + 32);
                if (p + 46 + nlen + elen + clen > cd_size) break;
                const char* nm = reinterpret_cast<const char*>(cd_ptr + p + 46);
                if (eq_norm_exact(nm, nlen, declared.data(), declared.size())) {
                    decl_pos = p;
                    break;
                }
                if (decl_ci_pos == std::string::npos && eq_norm_ci(nm, nlen, declared.data(), declared.size())) {
                    decl_ci_pos = p;
                }
                p += 46 + nlen + elen + clen;
            }
            if (decl_pos == std::string::npos) decl_pos = decl_ci_pos;
        }
        got = read_member_at(decl_pos, icon_out, first_why);
    }
    if (!got) {
        if (!declared.empty() && fallback_icon_pos == decl_pos) {
            second_why = first_why;
        } else {
            got = read_member_at(fallback_icon_pos, icon_out, second_why);
        }
        if (!got) {
            if (manifest_pos == std::string::npos) {
                error_out = "manifest";
            } else {
                error_out = "member(" + declared + ":" + first_why + ",icon.png:" + second_why + ")";
            }
            std::fclose(file);
            return false;
        }
    }
    (void)entries_seen;
    std::fclose(file);
    return true;
}

// Aspect-preserving nearest fit into side x side, transparent letterbox.
inline bool fit_square(const std::vector<uint8_t>& rgba, int w, int h, std::vector<uint8_t>& out) {
    if (w <= 0 || h <= 0 || rgba.size() != size_t(w) * size_t(h) * 4) return false;
    out.assign(size_t(side) * side * 4, 0);
    // Preserve the aspect ratio inside the square and centre the result.
    const double scale = std::min(double(side) / double(w), double(side) / double(h));
    int dw = std::max(1, int(std::lround(double(w) * scale)));
    int dh = std::max(1, int(std::lround(double(h) * scale)));
    dw = std::min(dw, side);
    dh = std::min(dh, side);
    const int ox = (side - dw) / 2;
    const int oy = (side - dh) / 2;
    // Premultiplied bilinear fetch; source pixels arrive straight (decoder order).
    const auto fetch = [&](double fx, double fy, double acc[4]) {
        const double cx = std::clamp(fx, 0.0, double(w) - 1.0);
        const double cy = std::clamp(fy, 0.0, double(h) - 1.0);
        const int x0 = int(std::floor(cx)), y0 = int(std::floor(cy));
        const int x1 = std::min(w - 1, x0 + 1), y1 = std::min(h - 1, y0 + 1);
        const double tx = cx - x0, ty = cy - y0;
        const double weights[4] = {(1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty};
        const int xs[4] = {x0, x1, x0, x1};
        const int ys[4] = {y0, y0, y1, y1};
        for (int i = 0; i < 4; ++i) {
            const uint8_t* p = &rgba[(size_t(ys[i]) * size_t(w) + size_t(xs[i])) * 4];
            const double a = double(p[3]) / 255.0;
            acc[0] += double(p[0]) * a * weights[i];
            acc[1] += double(p[1]) * a * weights[i];
            acc[2] += double(p[2]) * a * weights[i];
            acc[3] += double(p[3]) * weights[i];
        }
    };
    for (int y = 0; y < dh; ++y) {
        for (int x = 0; x < dw; ++x) {
            double acc[4] = {0, 0, 0, 0};
            if (dw < w || dh < h) {
                // Area average: every source pixel the target spans contributes by
                // its coverage, which removes the aliasing nearest-neighbour caused.
                const double sx0 = double(x) * w / dw, sx1 = double(x + 1) * w / dw;
                const double sy0 = double(y) * h / dh, sy1 = double(y + 1) * h / dh;
                const int ix0 = int(std::floor(sx0)), ix1 = std::min(w, int(std::ceil(sx1)));
                const int iy0 = int(std::floor(sy0)), iy1 = std::min(h, int(std::ceil(sy1)));
                double wsum = 0.0;
                for (int iy = iy0; iy < iy1; ++iy) {
                    for (int ix = ix0; ix < ix1; ++ix) {
                        const double cov = (std::min(sx1, double(ix) + 1.0) - std::max(sx0, double(ix))) *
                                           (std::min(sy1, double(iy) + 1.0) - std::max(sy0, double(iy)));
                        if (cov <= 0.0) continue;
                        const uint8_t* p = &rgba[(size_t(iy) * size_t(w) + size_t(ix)) * 4];
                        const double a = double(p[3]) / 255.0;
                        acc[0] += double(p[0]) * a * cov;
                        acc[1] += double(p[1]) * a * cov;
                        acc[2] += double(p[2]) * a * cov;
                        acc[3] += double(p[3]) * cov;
                        wsum += cov;
                    }
                }
                if (wsum > 0.0) {
                    for (double& v : acc) v /= wsum;
                }
            } else {
                fetch((double(x) + 0.5) * w / dw - 0.5, (double(y) + 0.5) * h / dh - 0.5, acc);
            }
            uint8_t* dst = &out[(size_t(oy + y) * side + size_t(ox + x)) * 4];
            dst[0] = uint8_t(std::clamp(std::lround(acc[0]), 0l, 255l));
            dst[1] = uint8_t(std::clamp(std::lround(acc[1]), 0l, 255l));
            dst[2] = uint8_t(std::clamp(std::lround(acc[2]), 0l, 255l));
            dst[3] = uint8_t(std::clamp(std::lround(acc[3]), 0l, 255l));
        }
    }
    // Rounded corners so the tile matches the rounded rows instead of a hard box.
    static const std::array<double, side * side> corner_lut = [] {
        std::array<double, side * side> lut{};
        const double radius = side * 0.24;
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                const double dx = std::min(double(x) + 0.5, double(side) - (double(x) + 0.5));
                const double dy = std::min(double(y) + 0.5, double(side) - (double(y) + 0.5));
                if (dx >= radius || dy >= radius) {
                    lut[size_t(y) * side + size_t(x)] = 1.0;
                } else {
                    const double ddx = radius - dx, ddy = radius - dy;
                    const double dist = std::sqrt(ddx * ddx + ddy * ddy);
                    lut[size_t(y) * side + size_t(x)] = std::clamp(radius - dist + 0.5, 0.0, 1.0);
                }
            }
        }
        return lut;
    }();
    for (size_t idx = 0; idx < size_t(side) * side; ++idx) {
        const double cover = corner_lut[idx];
        if (cover >= 1.0) continue;
        uint8_t* d = &out[idx * 4];
        if (!d[3]) continue;
        for (int c = 0; c < 4; ++c) d[c] = uint8_t(std::lround(double(d[c]) * cover));
    }
    return true;
}

struct Store {
    using Decoder = bool (*)(const std::vector<uint8_t>&, std::vector<uint8_t>&, int&, int&);
    Decoder decode = nullptr;      // PNG -> straight RGBA
    Inflater inflate_raw = nullptr;
    std::map<std::string, Ptr> icons;  // key: path + size + mtime
    std::map<std::string, bool> negative;
    std::deque<std::string> order;
    size_t live_bytes = 0;
    size_t hits = 0, misses = 0, failures = 0, evictions = 0;
    bool dirty = false;
    std::string last_error;        // why the most recent build() failed (diagnostics)

    void clear() {
        icons.clear(); negative.clear(); order.clear();
        live_bytes = 0;
        dirty = false;
    }
    // Cache-only lookup for the render path: never touches the filesystem.
    Ptr lookup(const std::string& identity) const {
        const auto it = icons.find(identity);
        return it == icons.end() ? Ptr() : it->second;
    }
    bool is_resolved(const std::string& identity) const {
        return icons.count(identity) != 0 || negative.count(identity) != 0;
    }
    void insert_resolved(const std::string& identity, Ptr icon, bool mark_dirty = true) {
        if (identity.empty() || is_resolved(identity)) return;
        if (!icon) {
            negative[identity] = true;
            ++failures;
            if (mark_dirty) dirty = true;
            return;
        }
        while ((icons.size() >= max_entries || live_bytes + icon->rgba.size() > max_live_bytes) && !order.empty()) {
            const std::string victim = order.front();
            order.pop_front();
            const auto it = icons.find(victim);
            if (it == icons.end()) continue;
            live_bytes -= it->second->rgba.size();
            icons.erase(it);
            ++evictions;
        }
        icons[identity] = icon;
        order.push_back(identity);
        live_bytes += icon->rgba.size();
        if (mark_dirty) dirty = true;
    }
    // identity: "path|size|mtime" so a replaced JAR re-extracts.
    Ptr get(const std::string& path, const std::string& identity) {
        const auto hit = icons.find(identity);
        if (hit != icons.end()) { ++hits; return hit->second; }
        const auto miss = negative.find(identity);
        if (miss != negative.end()) { ++misses; return Ptr(); }
        ++misses;
        Ptr icon = build(path, identity);
        insert_resolved(identity, icon, true);
        return icon;
    }
    Ptr build(const std::string& path, const std::string& identity,
              std::string* manifest_out = nullptr, uint64_t* jar_size_out = nullptr) {
        (void)identity;
        last_error.clear();
        if (!decode) { last_error = "no-decoder"; return Ptr(); }
        std::vector<uint8_t> bytes;
        if (!extract_jar_icon_and_manifest(path, bytes, manifest_out, jar_size_out, last_error, inflate_raw)) {
            return Ptr();
        }
        std::vector<uint8_t> rgba;
        int w = 0, h = 0;
        if (!decode(bytes, rgba, w, h)) { last_error = "decode"; return Ptr(); }
        std::vector<uint8_t> square;
        if (!fit_square(rgba, w, h, square)) { last_error = "fit"; return Ptr(); }
        auto icon = std::make_shared<Icon>();
        icon->width = side;
        icon->height = side;
        icon->rgba = std::move(square);
        return icon;
    }

    // Persistent binary disk cache: "PJIC0001" + uint32 count + records + CRC32.
    // Validated atomically in memory before replacing store contents.
    bool load_cache(const std::string& cache_path) {
        std::vector<uint8_t> buf;
        if (!read_whole(cache_path, max_cache_file_bytes, buf)) return false;
        if (buf.size() < 16 || std::memcmp(buf.data(), "PJIC0001", 8) != 0) return false;
        const uint32_t expected_crc = rd32(&buf[buf.size() - 4]);
        if (crc32_of(buf.data(), buf.size() - 4) != expected_crc) return false;
        const uint32_t total_records = rd32(&buf[8]);
        if (total_records > max_entries * 2u) return false;

        constexpr size_t tile_bytes = size_t(side) * size_t(side) * 4u;
        std::map<std::string, Ptr> next_icons;
        std::map<std::string, bool> next_neg;
        std::deque<std::string> next_order;
        size_t next_live = 0;
        size_t pos = 12;
        const size_t payload_end = buf.size() - 4;

        for (uint32_t i = 0; i < total_records; ++i) {
            if (pos + 3 > payload_end) return false;
            const uint16_t klen = rd16(&buf[pos]);
            pos += 2;
            if (klen == 0 || klen > 1024 || pos + klen + 1 > payload_end) return false;
            if (std::memchr(&buf[pos], '\0', klen) != nullptr) return false;
            std::string key(reinterpret_cast<const char*>(&buf[pos]), klen);
            pos += klen;
            const uint8_t kind = buf[pos++];
            if (kind == 0) {
                if (!next_icons.count(key)) next_neg[key] = true;
            } else if (kind == 1) {
                if (pos + tile_bytes > payload_end) return false;
                if (!next_icons.count(key) && next_icons.size() < max_entries &&
                    next_live + tile_bytes <= max_live_bytes) {
                    auto icon = std::make_shared<Icon>();
                    icon->width = side;
                    icon->height = side;
                    icon->rgba.assign(&buf[pos], &buf[pos + tile_bytes]);
                    next_icons[key] = icon;
                    next_order.push_back(key);
                    next_live += tile_bytes;
                    next_neg.erase(key);
                }
                pos += tile_bytes;
            } else {
                return false;
            }
        }
        if (pos != payload_end) return false;

        icons.swap(next_icons);
        negative.swap(next_neg);
        order.swap(next_order);
        live_bytes = next_live;
        dirty = false;
        return true;
    }

    void serialize_cache(std::vector<uint8_t>& buf) const {
        constexpr size_t tile_bytes = size_t(side) * size_t(side) * 4u;
        buf.clear();
        buf.reserve(16 + icons.size() * (tile_bytes + 48) + negative.size() * 48);
        buf.insert(buf.end(), {'P', 'J', 'I', 'C', '0', '0', '0', '1'});
        wr32(buf, 0); // patched below
        uint32_t count = 0;

        for (const auto& key : order) {
            const auto it = icons.find(key);
            if (it == icons.end() || !it->second || it->second->rgba.size() != tile_bytes) continue;
            if (key.empty() || key.size() > 1024) continue;
            if (buf.size() + 3 + key.size() + tile_bytes + 4 > max_cache_file_bytes) break;
            wr16(buf, uint16_t(key.size()));
            buf.insert(buf.end(), key.begin(), key.end());
            buf.push_back(1);
            buf.insert(buf.end(), it->second->rgba.begin(), it->second->rgba.end());
            ++count;
        }
        for (const auto& kv : negative) {
            if (!kv.second || icons.count(kv.first)) continue;
            if (kv.first.empty() || kv.first.size() > 1024) continue;
            if (count >= max_entries * 2u) break;
            if (buf.size() + 3 + kv.first.size() + 4 > max_cache_file_bytes) break;
            wr16(buf, uint16_t(kv.first.size()));
            buf.insert(buf.end(), kv.first.begin(), kv.first.end());
            buf.push_back(0);
            ++count;
        }
        buf[8] = uint8_t(count & 0xffu);
        buf[9] = uint8_t((count >> 8) & 0xffu);
        buf[10] = uint8_t((count >> 16) & 0xffu);
        buf[11] = uint8_t((count >> 24) & 0xffu);
        const uint32_t crc = crc32_of(buf.data(), buf.size());
        wr32(buf, crc);
    }

    static bool write_cache_bytes(const std::string& cache_path, const std::vector<uint8_t>& buf) {
        if (buf.size() < 16) return false;
        const std::string temporary = cache_path + ".tmp";
        std::FILE* file = std::fopen(temporary.c_str(), "wb");
        if (!file) return false;
        const bool written = std::fwrite(buf.data(), 1, buf.size(), file) == buf.size();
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
        if (std::rename(temporary.c_str(), cache_path.c_str()) != 0) {
            const std::string previous = cache_path + ".previous";
            std::remove(previous.c_str());
            const bool backed = std::rename(cache_path.c_str(), previous.c_str()) == 0;
            if (std::rename(temporary.c_str(), cache_path.c_str()) != 0) {
                if (backed) (void)std::rename(previous.c_str(), cache_path.c_str());
                std::remove(temporary.c_str());
                return false;
            }
            if (backed) std::remove(previous.c_str());
        }
        return true;
    }

    bool save_cache(const std::string& cache_path) {
        std::vector<uint8_t> buf;
        serialize_cache(buf);
        if (!write_cache_bytes(cache_path, buf)) return false;
        dirty = false;
        return true;
    }
};

}  // namespace game_icons
