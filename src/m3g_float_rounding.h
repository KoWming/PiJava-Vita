#pragma once
// Stage R72: make the binary32 narrowing strategy switchable at run time so the
// two variants can be compared inside one binary (cross-binary A/B is blocked:
// the harness re-derives the source fingerprint and rejects a stale VPK).
//
// On x87 every float expression may keep excess precision, so the volatile
// store is what forces binary32 rounding. ARM/ARM64 and SSE2 already round
// each single-precision operation, so there the plain expression is equivalent
// and avoids a memory round-trip per operation.
namespace m3g_float_rounding {
inline bool plain = []
{
#if defined(__arm__) || defined(__aarch64__) || defined(__x86_64__)
    return true;
#else
    return false;
#endif
}();
inline bool reference_requested = false; // set by the diagnostic marker
}
