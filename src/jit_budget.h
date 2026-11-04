#pragma once
#include <cstddef>
// Compile-time switch. 0 removes the leaf and region compilers, the executable
// code pool and their platform memory APIs from the binary; the interpreter keeps
// the same execution path and JIT diagnostics report "disabled". It is not the
// runtime switch (X.disable / J2ME_JIT=0), which only skips installation.
#ifndef J2ME_ENABLE_JIT
#define J2ME_ENABLE_JIT 1
#endif
// NSP/application-mode target. Memory is committed only for admitted hot code.
// Overrides are for controlled 2/8/16 MiB comparisons, not game-specific rules.
#ifndef J2ME_JIT_REGION_MIB
#define J2ME_JIT_REGION_MIB 16
#endif
#ifndef J2ME_JIT_LEAF_MIB
#define J2ME_JIT_LEAF_MIB 4
#endif
namespace jit_budget {
constexpr size_t RegionBytes=size_t(J2ME_JIT_REGION_MIB)*1024*1024;
constexpr size_t LeafBytes=size_t(J2ME_JIT_LEAF_MIB)*1024*1024;
constexpr size_t RegionEntries=2048, LeafEntries=512;
#if J2ME_ENABLE_JIT
static_assert(RegionBytes>=65536 && LeafBytes>=65536,"JIT budget too small");
#endif
}
