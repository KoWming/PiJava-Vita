// SPDX-License-Identifier: GPL-3.0-or-later
// Invocation-local M3G scratch payload only, never Java arrays.
// A default-initialized scalar object has a lifetime but an indeterminate value.
// A zero-initialized, separately owned plan bit MUST dominate every payload read.
#ifndef PIJAVA_M3G_SCRATCH_PAYLOAD_H
#define PIJAVA_M3G_SCRATCH_PAYLOAD_H
#include <cstdint>
#include <memory>
#include <new>
#include <type_traits>
#include <vector>
namespace m3g_scratch_payload {
template<class T> struct Allocator : std::allocator<T> {
    static_assert(std::is_same<T,uint32_t>::value||std::is_same<T,int32_t>::value,
                  "only the two fixed-width M3G scratch payloads are admitted");
    template<class U> struct rebind {using other=Allocator<U>;};
    Allocator() noexcept=default;
    template<class U> Allocator(const Allocator<U>&) noexcept {}
    template<class U> void construct(U* p) noexcept {
        static_assert(std::is_trivially_default_constructible<U>::value&&
                      std::is_trivially_destructible<U>::value,"scalar payload only");
        ::new(static_cast<void*>(p)) U; // deliberate default-init, NOT U()
    }
};
template<class T,class U> constexpr bool operator==(const Allocator<T>&,const Allocator<U>&) noexcept {return true;}
template<class T,class U> constexpr bool operator!=(const Allocator<T>&,const Allocator<U>&) noexcept {return false;}
template<class T> using Vector=std::vector<T,Allocator<T>>;
} // namespace m3g_scratch_payload
#endif
