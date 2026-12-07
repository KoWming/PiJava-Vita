static bool decode_png(const std::vector<uint8_t>& png, std::vector<uint8_t>& rgb, std::vector<uint8_t>& alpha, int& w, int& h, std::string& err) {
    static const uint8_t signature[8]={137,80,78,71,13,10,26,10};
    if(png.size()<8||std::memcmp(png.data(),signature,8)!=0){err="not png";return false;}
    w = 0; h = 0;
    int bit_depth = 0, color = 0, interlace = 0;
    bool seen_ihdr = false;
    std::vector<uint8_t> idat, plte, trns;
    size_t i = 8;
    while (png.size() - i >= 12) {
        uint32_t n = ru32(&png[i]);
        if (n > png.size() - i - 12) { err = "bad png chunk"; return false; }
        std::string type((const char*)&png[i + 4], 4);
        const uint8_t* body = &png[i + 8];
        if(type=="IHDR") {
            if(seen_ihdr||n!=13||body[10]!=0||body[11]!=0||body[12]>1){err="bad png header";return false;}
            const uint32_t width=ru32(body), height=ru32(body+4);
            if(!width||!height||width>4096||height>4096){err="bad png dimensions";return false;}
            w=int(width);h=int(height);bit_depth=body[8];color=body[9];interlace=body[12];seen_ihdr=true;
        }
        else if (type == "PLTE") plte.assign(body, body + n);
        else if (type == "tRNS") trns.assign(body, body + n);
        else if (type == "IDAT") idat.insert(idat.end(), body, body + n);
        else if (type == "IEND") break;
        i += size_t(n) + 12;
    }
    int channels = color == 2 ? 3 : color == 4 ? 2 : color == 6 ? 4 : 1;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || (color != 0 && color != 2 && color != 3 && color != 4 && color != 6)) {
        err = "png format c" + std::to_string(color) + " d" + std::to_string(bit_depth) + " i" + std::to_string(interlace);
        return false;
    }
    if ((color == 2 || color == 4 || color == 6) && bit_depth != 8 && bit_depth != 16) { err = "png depth"; return false; }
    if (bit_depth != 1 && bit_depth != 2 && bit_depth != 4 && bit_depth != 8 && bit_depth != 16) { err = "png depth"; return false; }
    if (color == 3 && bit_depth == 16) { err = "png depth"; return false; }
    // PNG permits all zlib window sizes up to 32 KiB, not only CMF 0x78.
    if (idat.size() < 8 || (idat[0] & 15) != 8 || (idat[0] >> 4) > 7 ||
        (((unsigned)idat[0] << 8) | idat[1]) % 31 != 0 || (idat[1] & 32)) {
        err = "png zlib"; return false;
    }
    static const int a7r[7] = {0, 0, 4, 0, 2, 0, 1};
    static const int a7c[7] = {0, 4, 0, 2, 0, 1, 0};
    static const int a7ri[7] = {8, 8, 8, 4, 4, 2, 2};
    static const int a7ci[7] = {8, 8, 4, 4, 2, 2, 1};
    int passes = interlace ? 7 : 1;
    auto pass_dim = [&](int pass, int& rows, int& cols) {
        if (!interlace) { rows = h; cols = w; return; }
        rows = h > a7r[pass] ? (h - a7r[pass] + a7ri[pass] - 1) / a7ri[pass] : 0;
        cols = w > a7c[pass] ? (w - a7c[pass] + a7ci[pass] - 1) / a7ci[pass] : 0;
    };
    size_t raw_size = 0;
    for (int pass = 0; pass < passes; ++pass) {
        int rows = 0, cols = 0; pass_dim(pass, rows, cols);
        if (!rows || !cols) continue;
        // Dimensions <=4096, channels <=4, depth <=16 bound each row to
        // 32768 bytes and the complete stream below 129 MiB, even on size_t32.
        raw_size += size_t(rows) * (1 + (size_t(cols) * channels * bit_depth + 7) / 8);
    }
    // Only the new 16-bit feature is budgeted: 128 MiB raw + 64 MiB output
    // would exceed Vita's entire 192 MiB heap, before source/IDAT/VM state.
    // A 64 MiB raw cap keeps its workspace within the legacy RGBA8 envelope;
    // retain the existing 4096 dimension cap and all legacy depth behavior.
    if (bit_depth == 16 && raw_size > 64u * 1024u * 1024u) { err = "png 16-bit budget"; return false; }
#if defined(J2ME_HOST_VITA)
    // On Vita's fixed 192 MiB -fno-exceptions heap, raw + rgb(3B) + alpha(1B)
    // for a 4096x4096 RGBA8 image would allocate 128 MiB simultaneously.
    if (uint64_t(raw_size) + uint64_t(w) * uint64_t(h) * 4ull > 64ull * 1024ull * 1024ull) {
        err = "png memory budget"; return false;
    }
#endif
    std::vector<uint8_t> raw(raw_size ? raw_size : 1);
    unsigned long dlen = raw.size(), slen = idat.size() - 6;
    bool inflated=false;
#if J2ME_OPT_FAST_PNG
    // Reuse the already bundled stb decoder's bounded Huffman fast table.
    // Keep the existing PNG parser (palettes, Adam7, filters and tRNS), and
    // the strict ZIP decompressor unchanged. Adler mismatch/unsupported input
    // falls back to puff rather than silently changing legacy compatibility.
    if(raw_size<=size_t(INT_MAX) && slen<=unsigned(INT_MAX)) {
        const int got=stbi_zlib_decode_noheader_buffer(reinterpret_cast<char*>(raw.data()),int(raw_size),
            reinterpret_cast<const char*>(idat.data()+2),int(slen));
        if(got>=0 && size_t(got)==raw_size) {
            uint32_t a=1,b=0;
            for(size_t off=0;off<raw_size;) {
                const size_t end=std::min(raw_size,off+5552);
                while(off<end){a+=raw[off++];b+=a;}
                a%=65521u;b%=65521u;
            }
            inflated=((b<<16)|a)==ru32(idat.data()+idat.size()-4);
            if(inflated)++VMS_RS(g_png_fast);
        }
    }
#endif
    if(!inflated) {
        ++VMS_RS(g_png_fallback);
        if (puff(raw.data(), &dlen, idat.data() + 2, &slen) != 0 || dlen < raw_size) { err = "png inflate"; return false; }
    }
    rgb.assign((size_t)w * h * 3, 0);
    alpha.assign((size_t)w * h, 255);
    auto paeth = [](int a, int b, int c) {
        int pp = a + b - c, pa = std::abs(pp - a), pb = std::abs(pp - b), pc = std::abs(pp - c);
        if (pa <= pb && pa <= pc) return a;
        return pb <= pc ? b : c;
    };
    size_t p = 0;
    for (int pass = 0; pass < passes; ++pass) {
        int rows = 0, cols = 0; pass_dim(pass, rows, cols);
        if (!rows || !cols) continue;
        int row_bytes = (cols * channels * bit_depth + 7) / 8;
        int filter_bpp = std::max(1, (channels * bit_depth) / 8);
        std::vector<uint8_t> prev(row_bytes, 0), cur(row_bytes, 0);
        for (int ry = 0; ry < rows; ++ry) {
            if (p >= raw.size() || size_t(row_bytes) > raw.size() - p - 1) { err = "png short"; return false; }
            int filter = raw[p++];
            for (int x = 0; x < row_bytes; ++x) {
                int v = raw[p++], a = x >= filter_bpp ? cur[x - filter_bpp] : 0, b = prev[x], c = x >= filter_bpp ? prev[x - filter_bpp] : 0;
                if (filter == 1) v += a; else if (filter == 2) v += b; else if (filter == 3) v += (a + b) / 2; else if (filter == 4) v += paeth(a, b, c);
                else if (filter) { err = "png filter"; return false; }
                cur[x] = (uint8_t)v;
            }
            // Sample indices are <cols*channels; the complete row was checked
            // above. Keep all 16 bits until tRNS comparison, then take high byte.
            auto sample = [&](int x) {
                if (bit_depth == 16) return int(cur[x * 2]) * 256 + cur[x * 2 + 1];
                int bit = x * bit_depth;
                int byte = cur[bit >> 3];
                int shift = 8 - bit_depth - (bit & 7);
                return (byte >> shift) & ((1 << bit_depth) - 1);
            };
            auto byte_sample = [&](int x) { return sample(x) >> (bit_depth == 16 ? 8 : 0); };
            for (int rx = 0; rx < cols; ++rx) {
                int r = 0, g = 0, b = 0, a = 255, s = sample(rx);
                if (color == 0) {
                    r = g = b = bit_depth == 16 ? s >> 8 : bit_depth == 8 ? s : s * 255 / ((1 << bit_depth) - 1);
                    if (trns.size() >= 2 && s == (int)((trns[0] << 8) | trns[1])) a = 0;
                } else if (color == 2) {
                    r = byte_sample(rx * 3); g = byte_sample(rx * 3 + 1); b = byte_sample(rx * 3 + 2);
                    if (trns.size() >= 6) {
                        if (bit_depth == 16) {
                            if (sample(rx * 3) == ((trns[0] << 8) | trns[1]) &&
                                sample(rx * 3 + 1) == ((trns[2] << 8) | trns[3]) &&
                                sample(rx * 3 + 2) == ((trns[4] << 8) | trns[5])) a = 0;
                        } else if (r == trns[1] && g == trns[3] && b == trns[5]) a = 0;
                    }
                } else if (color == 3) {
                    if (s * 3 + 2 < (int)plte.size()) { r = plte[s * 3]; g = plte[s * 3 + 1]; b = plte[s * 3 + 2]; }
                    if (s < (int)trns.size()) a = trns[s];
                } else if (color == 4) {
                    r = g = b = byte_sample(rx * 2); a = byte_sample(rx * 2 + 1);
                } else {
                    r = byte_sample(rx * 4); g = byte_sample(rx * 4 + 1); b = byte_sample(rx * 4 + 2); a = byte_sample(rx * 4 + 3);
                }
                int x = interlace ? a7c[pass] + rx * a7ci[pass] : rx;
                int y = interlace ? a7r[pass] + ry * a7ri[pass] : ry;
                size_t di = ((size_t)y * w + x);
                rgb[di * 3] = (uint8_t)r; rgb[di * 3 + 1] = (uint8_t)g; rgb[di * 3 + 2] = (uint8_t)b;
                alpha[di] = (uint8_t)a;
            }
            prev.swap(cur);
        }
    }
    return true;
}
