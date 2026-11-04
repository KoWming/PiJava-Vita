#ifndef J2ME_HOST_PLATFORM_H
#define J2ME_HOST_PLATFORM_H
// Target host selection. Include this before any platform conditional in this
// tree and test J2ME_HOST_* rather than a compiler-specific macro, so a new
// target adds one branch here instead of another #ifdef spread over the sources.
//
// J2ME_HOST_EMBEDDED marks hosts that own their main loop, acquire a
// presentation slot explicitly and pump audio from the host turn instead of
// inside host_events(). It covers behaviour only; it must never stand in for the
// concrete service layer. J2ME_HOST_SWITCH means libnx + deko3d + audout and
// J2ME_HOST_VITA means VitaSDK + GXM + sceAudioOut; neither host may pull in the
// other's headers or services.
//
// A build may preselect the host (-DJ2ME_HOST_VITA=1) for toolchains that do not
// define the compiler macro. The compiler macro is only the fallback.

#if defined(J2ME_HOST_SWITCH) || defined(J2ME_HOST_VITA) || defined(J2ME_HOST_DESKTOP)
// Preselected by the build system; fall through to the consistency checks.
#elif defined(__SWITCH__)
#  define J2ME_HOST_SWITCH 1
#elif defined(__vita__)
#  define J2ME_HOST_VITA 1
#else
#  define J2ME_HOST_DESKTOP 1
#endif

#if defined(J2ME_HOST_SWITCH) && defined(J2ME_HOST_VITA)
#  error "J2ME_HOST_SWITCH and J2ME_HOST_VITA are mutually exclusive"
#endif

#if defined(J2ME_HOST_SWITCH) || defined(J2ME_HOST_VITA)
#  define J2ME_HOST_EMBEDDED 1
#endif

// The embedded hosts differ in word size and instruction set: Switch is aarch64
// and Vita is armv7-a+simd with the hard-float AAPCS (__ARM_PCS_VFP). Code that
// previously tested __aarch64__ for "is this a console build" has to choose the
// narrower predicate.
#if defined(J2ME_HOST_VITA)
#  define J2ME_HOST_32BIT 1
#endif

#endif
