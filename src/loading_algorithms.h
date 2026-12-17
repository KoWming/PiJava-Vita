#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

// Bounded, VM-independent algorithms. UTF codecs are the VM's existing
// UTF-16-code-unit helpers, not a Unicode-scalar or strict UTF-8 conversion.
namespace j2me_loading {
constexpr size_t max_utf_bytes = 65535;
constexpr size_t max_fully_bytes = 64 * 1024;
constexpr size_t max_text_bytes = 192 * 1024;

template<class Append>
bool decode_modified_utf(const uint8_t* bytes, size_t len, std::string& out, Append append) {
    if (len > max_utf_bytes) return false;
    std::string built;
    built.reserve(len);
    for (size_t i = 0; i < len;) {
        const unsigned a = bytes[i++];
        unsigned ch;
        // Deliberately match java/java/io/DataInputStream.java: raw NUL,
        // overlong two/three-byte encodings and unpaired surrogates are legal.
        if (a <= 127) ch = a;
        else if ((a & 224) == 192) {
            if (i >= len) return false;
            const unsigned b = bytes[i++];
            if ((b & 192) != 128) return false;
            ch = ((a & 31) << 6) | (b & 63);
        } else if ((a & 240) == 224) {
            if (len - i < 2) return false;
            const unsigned b = bytes[i++], c = bytes[i++];
            if ((b & 192) != 128 || (c & 192) != 128) return false;
            ch = ((a & 15) << 12) | ((b & 63) << 6) | (c & 63);
        } else return false;
        append(built, int(ch));
    }
    out.swap(built);
    return true;
}

template<class Next, class Append>
bool replace_code_units(const std::string& text, int from, int to, std::string& out,
                        Next next, Append append) {
    if (text.size() > max_text_bytes || unsigned(from) > 65535 || unsigned(to) > 65535) return false;
    std::string built;
    built.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const int ch = next(text, i);
        append(built, ch == from ? to : ch);
        if (built.size() > max_text_bytes) return false;
    }
    out.swap(built);
    return true;
}
// Match String.hashCode's length()/charAt() units, not Unicode scalars or
// normalized UTF-8. In particular, Next is the VM's permissive utf8_next.
// Outputs are committed only after the complete bounded scan succeeds.
template<class Next>
bool string_hash_code(const std::string& text, int32_t& out, size_t& units, Next next) {
    if (text.size() > max_text_bytes) return false;
    uint32_t hash = 0;
    size_t decoded = 0;
    const size_t n = text.size();
    const uint8_t* p = reinterpret_cast<const uint8_t*>(text.data());
    for (size_t i = 0; i < n;) {
        const uint8_t b = p[i];
        if (b < 0x80u) {
            hash = hash * UINT32_C(31) + uint32_t(b);
            ++i;
            ++decoded;
            continue;
        }
        const size_t before = i;
        const int ch = next(text, i);
        // A negative charAt result would throw on the native Java path. Never
        // swallow it, truncate it to a char, or allow a non-progressing codec.
        if (ch < 0 || i <= before || i > n) return false;
        hash = hash * UINT32_C(31) + static_cast<uint32_t>(ch);
        ++decoded;
    }
    // Both casts are representable. This gives Java's signed 32-bit result
    // without signed overflow or an implementation-defined unsigned cast.
    out = hash <= UINT32_C(0x7fffffff) ? static_cast<int32_t>(hash) :
        -1 - static_cast<int32_t>(UINT32_MAX - hash);
    units = decoded;
    return true;
}
} // namespace j2me_loading
