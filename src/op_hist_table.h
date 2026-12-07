// Bytecode histogram storage (R111): fixed table, part of the exec domain.
#ifndef J2ME_OP_HIST_TABLE_H
#define J2ME_OP_HIST_TABLE_H
#include <cstdint>
struct op_hist_table {
    uint32_t c[256] = {};
};
#endif
