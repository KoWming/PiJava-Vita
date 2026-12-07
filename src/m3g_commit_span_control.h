#ifndef J2ME_M3G_COMMIT_SPAN_CONTROL_H
#define J2ME_M3G_COMMIT_SPAN_CONTROL_H
// SPDX-License-Identifier: GPL-3.0-or-later
// Experimental rectangular HALF commit replay. Default/reference selects the
// original rectangular bounds; this control never selects the compact layout.
// Native VM-owned metadata only: no Java roots, I/O, clocks or J2S5 fields.
#include <type_traits>
namespace m3g_commit_span {
struct Control {
    bool requested_enable;
    bool reference;
    bool effective_enable() const noexcept {return requested_enable&&!reference;}
};
static_assert(std::is_trivial<Control>::value&&std::is_standard_layout<Control>::value,
              "commit-span cold control must remain plain VM-owned metadata");
} // namespace m3g_commit_span
#endif
