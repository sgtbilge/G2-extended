// G2fresh's speed-ups to Gearmulator's ColdFire core (re/notes/g2-hardware-and-emulation.md §3.9.7), included by the
// core's cfCpu.h as emu/CMakeLists.txt patches it. They change how fast the core runs, not what it computes: the
// same instructions with the same results, flags, cycle counts and bus accesses in the same order.
#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#ifdef _MSC_VER
#include <cstdlib>
#endif

#if defined(__GNUC__) || defined(__clang__)
#define G2_CF_INLINE __attribute__((always_inline))
#else
#define G2_CF_INLINE
#endif

// A handler of the chain (cfFast.inl) ends with a guaranteed tail call of the next one where the compiler has it and
// the calling convention passes the chain's six values in registers (not on Windows: four). Elsewhere, or with
// G2_CF_NO_TAIL, it returns to a loop that calls the next one, and the values are the loop's variables.
#if !defined(G2_CF_NO_TAIL) && !defined(_WIN32) && (defined(__aarch64__) || defined(__x86_64__)) && defined(__has_cpp_attribute)
#if __has_cpp_attribute(clang::musttail)
#define G2_CF_TAIL [[clang::musttail]]
#elif __has_cpp_attribute(gnu::musttail)
#define G2_CF_TAIL [[gnu::musttail]]
#endif
#endif
#ifdef G2_CF_TAIL
#define G2_CF_REF
#else
#define G2_CF_REF &
#endif

namespace coldfire
{
	// big-endian words and longs in plain memory, at any alignment
	inline uint16_t swap16(const uint16_t _v)
	{
#ifdef _MSC_VER
		return _byteswap_ushort(_v);
#else
		return __builtin_bswap16(_v);
#endif
	}
	inline uint32_t swap32(const uint32_t _v)
	{
#ifdef _MSC_VER
		return _byteswap_ulong(_v);
#else
		return __builtin_bswap32(_v);
#endif
	}
	inline uint16_t loadBe16(const uint8_t* _p)
	{
		uint16_t v;
		std::memcpy(&v, _p, sizeof v);
		return std::endian::native == std::endian::little ? swap16(v) : v;
	}
	inline uint32_t loadBe32(const uint8_t* _p)
	{
		uint32_t v;
		std::memcpy(&v, _p, sizeof v);
		return std::endian::native == std::endian::little ? swap32(v) : v;
	}
	inline void storeBe16(uint8_t* _p, uint16_t _v)
	{
		if(std::endian::native == std::endian::little) _v = swap16(_v);
		std::memcpy(_p, &_v, sizeof _v);
	}
	inline void storeBe32(uint8_t* _p, uint32_t _v)
	{
		if(std::endian::native == std::endian::little) _v = swap32(_v);
		std::memcpy(_p, &_v, sizeof _v);
	}
}
