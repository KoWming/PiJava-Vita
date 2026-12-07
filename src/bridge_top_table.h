// bridge_top_table.h — R98 fixed-size per-Method attribution for the outermost
// native dispatch (diagnostic only). Keys are Method* identities; values are
// wall microseconds accumulated over the epoch. Never serialized.
#ifndef J2ME_BRIDGE_TOP_TABLE_H
#define J2ME_BRIDGE_TOP_TABLE_H
#include <cstdint>
struct bridge_top_table {
    uintptr_t key[16] = {};
    uint64_t us[16] = {};
    uint64_t calls[16] = {};
    int n = 0;
    uint64_t other_us = 0;
};
#endif
