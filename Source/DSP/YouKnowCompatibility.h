#pragma once

#include "ProtocodusDSP/Math/Builtins.h"
#include "ProtocodusDSP/Math/Simd.h"

#include <array>
#include <cstddef>
#include <type_traits>
#include <utility>

#if __cplusplus >= 202002L || (defined(_MSVC_LANG) && _MSVC_LANG >= 202002L)
#include <bit>
#include <span>
#endif

namespace youknow
{
// The correctly rounded IEEE square root, as one instruction. std::sqrt on a
// double is the C library's sqrt, and a host that compiles with -fno-builtin
// (the Rack toolchain does) turns every call into a real libm call. GCC
// inlines __builtin_sqrt; Clang still lowers it to that libm call while errno
// is observable, so it needs the elementwise builtin, which has no errno.
// Either way the result is the same correctly rounded root.
[[nodiscard]] inline double inlineSqrt(double value) noexcept { return protocodus::dsp::math::Sqrt(value); }

[[nodiscard]] inline float inlineSqrt(float value) noexcept { return protocodus::dsp::math::Sqrt(value); }

[[nodiscard]] inline double inlineAbs(double value) noexcept { return protocodus::dsp::math::Abs(value); }

[[nodiscard]] inline float inlineAbs(float value) noexcept { return protocodus::dsp::math::Abs(value); }

[[nodiscard]] inline double inlineFloor(double value) noexcept { return protocodus::dsp::math::Floor(value); }

[[nodiscard]] inline float inlineFloor(float value) noexcept { return static_cast<float>(protocodus::dsp::math::Floor(static_cast<double>(value))); }

[[nodiscard]] inline double inlineCopysign(double magnitude, double sign) noexcept
{
    return protocodus::dsp::math::Copysign(magnitude, sign);
}

[[nodiscard]] inline float inlineCopysign(float magnitude, float sign) noexcept
{
    return protocodus::dsp::math::Copysign(magnitude, sign);
}

// Portable two-lane IEEE-754 double vector compatible with native ARM64,
// x86_64 and Reason Rack Extension phdsp64/phdsp32 (__BIGGEST_ALIGNMENT__ == 8).
// ProtocodusDSP's Double2 wraps the vector in a packed struct aligned to 8
// rather than a typedef: SDK Clang 15.0.7 drops a typedef's lowered alignment
// across references/pointers and emits aligned x86_64 SSE loads/stores
// (movapd) that fault on 8-aligned heap members.
#if defined(PROTOCODUSDSP_VECTOR_LANES)
#define YOUKNOW_HAS_DOUBLE2_SIMD 1
#endif
// Compilers without GNU vectors (MSVC) get ProtocodusDSP's two-double array,
// with the same interface and the same per-lane arithmetic, so code written
// only in Double2 builds everywhere. YOUKNOW_HAS_DOUBLE2_SIMD still selects
// the paths that keep a separate scalar form.
using Double2 = protocodus::dsp::math::Double2;
static_assert(sizeof(Double2) == 16 && alignof(Double2) == 8,
              "unaligned 128-bit SIMD vector");
[[nodiscard]] inline Double2 double2Pack(double low, double high) noexcept
{
    return Double2::Of(low, high);
}
[[nodiscard]] inline Double2 double2Splat(double value) noexcept
{
    return Double2::Splat(value);
}
// Double2::Load/Store use __builtin_memcpy, not std::memcpy: the Rack
// toolchain compiles with -fno-builtin, which turns std::memcpy into a real
// call into the C library for every load and store. The builtin stays a fixed
// 16-byte copy, lowered to one unaligned vector move. The bytes are the same.
[[nodiscard]] inline Double2 double2Load(const double* ptr) noexcept
{
    return Double2::Load(ptr);
}
inline void double2Store(double* ptr, Double2 value) noexcept
{
    value.Store(ptr);
}
[[nodiscard]] inline double double2Low(Double2 value) noexcept
{
    return value[0];
}
[[nodiscard]] inline double double2High(Double2 value) noexcept
{
    return value[1];
}
// MulAdd / MulSub keep multiply-add / multiply-subtract inside a single
// built-in vector expression on .v so statement-local FP contraction
// (-ffp-contract=on on native ARM64, -ffp-contract=off on phdsp64/SSE2)
// matches scalar double to 0 ULP; C++ operator* + operator+ boundaries
// suppress contraction.
[[nodiscard]] inline Double2 double2MulAdd(Double2 addend, Double2 a, Double2 b) noexcept
{
    return protocodus::dsp::math::MulAdd(addend, a, b);
}
[[nodiscard]] inline Double2 double2MulSub(Double2 minuend, Double2 a, Double2 b) noexcept
{
    return protocodus::dsp::math::MulSub(minuend, a, b);
}

// Shared DSP is also consumed by C++17 hosts. Keep C++20 clients' span API,
// and supply only the dynamic view operations used by the firmware paths on
// older toolchains. The view never owns or allocates its backing storage.
#if defined(__cpp_lib_span) && __cpp_lib_span >= 202002L
template <typename T>
using Span = std::span<T>;
#else
template <typename T>
class Span
{
public:
    constexpr Span() noexcept = default;
    constexpr Span(T* data, std::size_t count) noexcept : data_(data), size_(count) {}

    template <typename U, std::size_t N,
              std::enable_if_t<std::is_convertible_v<U (*)[], T (*)[]>, int> = 0>
    constexpr Span(U (&data)[N]) noexcept : data_(data), size_(N) {}

    template <typename Container,
              typename U = std::remove_pointer_t<decltype(std::declval<Container&>().data())>,
              std::enable_if_t<std::is_convertible_v<
                  U (*)[], T (*)[]>, int> = 0>
    constexpr Span(Container& data) noexcept : data_(data.data()), size_(data.size()) {}

    template <typename Container,
              typename U = std::remove_pointer_t<decltype(std::declval<const Container&>().data())>,
              std::enable_if_t<std::is_convertible_v<
                  U (*)[], T (*)[]>, int> = 0>
    constexpr Span(const Container& data) noexcept : data_(data.data()), size_(data.size()) {}

    constexpr T* data() const noexcept { return data_; }
    constexpr std::size_t size() const noexcept { return size_; }
    constexpr bool empty() const noexcept { return size_ == 0; }
    constexpr T& operator[](std::size_t index) const noexcept { return data_[index]; }
    constexpr T* begin() const noexcept { return data_; }
    constexpr T* end() const noexcept { return size_ == 0 ? data_ : data_ + size_; }
    constexpr Span first(std::size_t count) const noexcept { return { data_, count }; }
    constexpr Span subspan(std::size_t offset, std::size_t count) const noexcept
    { return { offset == 0 ? data_ : data_ + offset, count }; }
    constexpr Span subspan(std::size_t offset) const noexcept
    { return subspan(offset, size_ - offset); }

private:
    T* data_ = nullptr;
    std::size_t size_ = 0;
};
#endif

// Exactly the correctly rounded float/double constants used by std::numbers.
namespace numbers
{
template <typename T>
inline constexpr T pi_v = static_cast<T>(3.141592653589793238462643383279502884L);
inline constexpr double pi = pi_v<double>;
}

#if defined(__cpp_lib_bit_cast) && __cpp_lib_bit_cast >= 201806L
template <typename To, typename From>
constexpr To bitCast(const From& value) noexcept
{
    return std::bit_cast<To>(value);
}
#else
template <typename To, typename From>
To bitCast(const From& value) noexcept
{
    static_assert(sizeof(To) == sizeof(From));
    static_assert(std::is_trivially_copyable_v<To> && std::is_trivially_copyable_v<From>);
    To result;
    // As in Double2::Load: under -fno-builtin std::memcpy is a library call;
    // MemCopy lowers to __builtin_memcpy.
    protocodus::dsp::math::MemCopy(&result, &value, sizeof(result));
    return result;
}
#endif
} // namespace youknow
