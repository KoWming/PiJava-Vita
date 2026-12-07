// SPDX-License-Identifier: GPL-3.0-or-later
// Only-touched-cells rollback log (00.73).  Standalone so both the fused kernel
// and the A2 caller can include it without ordering constraints.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace m3g_a2_backup {

// Only-touched-cells undo log ("row-level" backup in the 00.73 sense): instead of
// copying the whole submesh rectangle, the commit loop records exactly the cells
// it is about to overwrite.  A later half that declines restores them in reverse.
// Cost scales with written pixels (~triangle area), not with the bounding box.
struct UndoLog {
    std::vector<uint32_t> off;    // cell offset from base, row-major
    std::vector<int32_t> color;   // pre-write colour
    std::vector<int16_t> depth;   // pre-write depth (only meaningful with has_depth)
    int64_t base = 0;
    bool has_depth = false;
    bool active = false;

    void reset(int64_t first_index, bool with_depth) {
        off.clear(); color.clear(); depth.clear();
        base = first_index; has_depth = with_depth; active = true;
    }
    void save(int64_t index, int32_t c, int16_t d) {
        off.push_back(uint32_t(index - base));
        color.push_back(c);
        depth.push_back(d);
    }
    std::size_t cells() const { return off.size(); }
    void restore(int32_t* px, int16_t* dp) const {
        for (std::size_t i = off.size(); i-- > 0;) {
            const int64_t at = base + int64_t(off[i]);
            px[at] = color[i];
            if (has_depth && dp) dp[at] = depth[i];
        }
    }
    void finish() { off.clear(); color.clear(); depth.clear(); active = false; }
};

} // namespace m3g_a2_backup
