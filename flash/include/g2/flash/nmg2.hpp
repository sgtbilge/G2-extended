// Nord Modular G2 OS (.nmg2) binary header parser, LZO1X decompressor, and
// BOOT_128.bin-exact verifier. Pure C++20 with zero external dependencies.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace g2::flash {

inline constexpr std::size_t kNmg2HeaderSize = 0x2D4;
inline constexpr std::size_t kNmg2SectionHdrSize = 0x2C;
inline constexpr std::uint32_t kNmg2MaxSections = 16;
inline constexpr std::uint32_t kNmg2MaxOsSize = 0x3BFC00;
inline constexpr std::uint32_t kColdfireDramMin = 0x30000400;
inline constexpr std::uint32_t kColdfireDramMax = 0x303C0000;
inline constexpr std::uint32_t kColdfireSramMin = 0x20000000;
inline constexpr std::uint32_t kColdfireSramMax = 0x20001000;

struct Nmg2Section {
    std::uint32_t index = 0;
    std::string name; // 4 ASCII chars
    std::uint8_t nameRaw[4] = {};
    std::uint32_t offset = 0;
    std::uint32_t usize = 0;
    std::uint32_t addr = 0;
    std::uint32_t uchks = 0;
    std::uint32_t csize = 0;
    std::uint32_t cchks = 0;
};

struct Nmg2Header {
    std::uint16_t version = 0; // e.g. 0x00A2 = v1.62, 0x00C8 = v2.00
    std::uint8_t hdrType = 0;
    std::uint8_t hdrFlags = 0;
    std::uint16_t hdrField4 = 0;
    std::uint16_t hdrChecksum = 0;
    std::uint16_t calcHeaderChecksum = 0;
    std::uint32_t numSections = 0;
    std::vector<Nmg2Section> sections;
};

struct Nmg2Verification {
    bool ok = false;
    Nmg2Header header;
    std::vector<std::string> errors;
};

// One's-complement byte sums matching BOOT_128.bin @ 0x81d4 + not.l.
std::uint32_t onesComplementSum32(std::span<const std::uint8_t> data);
std::uint16_t onesComplementSum16(std::span<const std::uint8_t> data);

// Safe LZO1X decompressor matching BOOT_128.bin @ 0x6bf0.
// Returns std::nullopt if the stream is truncated, corrupt, or exceeds maxOutput.
std::optional<std::vector<std::uint8_t>> lzo1xDecompress(
    std::span<const std::uint8_t> src,
    std::size_t maxOutput = kNmg2MaxOsSize);

// Parses the 0x2D4-byte NMG2 header without decompressing sections.
std::optional<Nmg2Header> parseNmg2Header(std::span<const std::uint8_t> data, std::string* error = nullptr);

// Runs every check performed by BOOT_128.bin before flashing: header type/checksum,
// section count/names/bounds/address ranges, LZO1X decompression, and section checksums.
Nmg2Verification verifyNmg2Image(std::span<const std::uint8_t> data);

} // namespace g2::flash
