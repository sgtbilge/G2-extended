#include "g2/flash/nmg2.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace g2::flash {
namespace {

std::uint16_t readBe16(const std::uint8_t* p)
{
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

std::uint32_t readBe32(const std::uint8_t* p)
{
    return (static_cast<std::uint32_t>(p[0]) << 24)
         | (static_cast<std::uint32_t>(p[1]) << 16)
         | (static_cast<std::uint32_t>(p[2]) << 8)
         | static_cast<std::uint32_t>(p[3]);
}

} // namespace

std::uint32_t onesComplementSum32(std::span<const std::uint8_t> data)
{
    std::uint32_t sum = 0;
    for (const std::uint8_t b : data)
        sum += b;
    return ~sum;
}

std::uint16_t onesComplementSum16(std::span<const std::uint8_t> data)
{
    std::uint32_t sum = 0;
    for (const std::uint8_t b : data)
        sum += b;
    return static_cast<std::uint16_t>(~sum);
}

std::optional<std::vector<std::uint8_t>> lzo1xDecompress(
    std::span<const std::uint8_t> src,
    std::size_t maxOutput)
{
    if (src.empty())
        return std::nullopt;

    std::vector<std::uint8_t> out;
    std::size_t ip = 0;
    const std::size_t n = src.size();

    auto need = [&](std::size_t count) -> bool {
        return ip <= n && count <= n - ip;
    };

    auto copyLiterals = [&](std::size_t count) -> bool {
        if (!need(count) || out.size() + count > maxOutput)
            return false;
        out.insert(out.end(), src.begin() + static_cast<std::ptrdiff_t>(ip),
                   src.begin() + static_cast<std::ptrdiff_t>(ip + count));
        ip += count;
        return true;
    };

    auto copyMatch = [&](std::size_t dist, std::size_t length) -> bool {
        if (dist == 0 || dist > out.size() || out.size() + length > maxOutput)
            return false;
        for (std::size_t i = 0; i < length; ++i)
            out.push_back(out[out.size() - dist]);
        return true;
    };

    enum class State { Main, FirstLiteralRun, Match, MatchDone };
    State state = State::Main;
    std::size_t t = src[ip];

    if (t > 17) {
        ++ip;
        t -= 17;
        if (t < 4) {
            if (!copyLiterals(t) || !need(1))
                return std::nullopt;
            t = src[ip++];
            state = State::Match;
        } else {
            if (!copyLiterals(t))
                return std::nullopt;
            state = State::FirstLiteralRun;
        }
    }

    for (;;) {
        if (state == State::Main) {
            if (!need(1))
                return std::nullopt;
            t = src[ip++];
            if (t >= 16) {
                state = State::Match;
                continue;
            }
            if (t == 0) {
                while (true) {
                    if (!need(1))
                        return std::nullopt;
                    if (src[ip] != 0)
                        break;
                    t += 255;
                    ++ip;
                }
                t += 15 + src[ip++];
            }
            if (!copyLiterals(t + 3))
                return std::nullopt;
            state = State::FirstLiteralRun;
        }

        if (state == State::FirstLiteralRun) {
            if (!need(1))
                return std::nullopt;
            t = src[ip++];
            if (t >= 16) {
                state = State::Match;
                continue;
            }
            if (!need(1))
                return std::nullopt;
            const std::size_t dist = 1 + 0x800 + (t >> 2) + (static_cast<std::size_t>(src[ip++]) << 2);
            if (!copyMatch(dist, 3))
                return std::nullopt;
            state = State::MatchDone;
        }

        if (state == State::Match) {
            for (;;) {
                if (t >= 64) {
                    if (!need(1))
                        return std::nullopt;
                    const std::size_t dist = 1 + ((t >> 2) & 7) + (static_cast<std::size_t>(src[ip++]) << 3);
                    const std::size_t length = (t >> 5) - 1 + 2;
                    if (!copyMatch(dist, length))
                        return std::nullopt;
                } else if (t >= 32) {
                    t &= 31;
                    if (t == 0) {
                        while (true) {
                            if (!need(1))
                                return std::nullopt;
                            if (src[ip] != 0)
                                break;
                            t += 255;
                            ++ip;
                        }
                        t += 31 + src[ip++];
                    }
                    if (!need(2))
                        return std::nullopt;
                    const std::size_t lo = src[ip];
                    const std::size_t hi = src[ip + 1];
                    ip += 2;
                    const std::size_t dist = 1 + ((lo | (hi << 8)) >> 2);
                    if (!copyMatch(dist, t + 2))
                        return std::nullopt;
                } else if (t >= 16) {
                    std::size_t dist = (t & 8) << 11;
                    t &= 7;
                    if (t == 0) {
                        while (true) {
                            if (!need(1))
                                return std::nullopt;
                            if (src[ip] != 0)
                                break;
                            t += 255;
                            ++ip;
                        }
                        t += 7 + src[ip++];
                    }
                    if (!need(2))
                        return std::nullopt;
                    const std::size_t lo = src[ip];
                    const std::size_t hi = src[ip + 1];
                    ip += 2;
                    dist += (lo | (hi << 8)) >> 2;
                    if (dist == 0)
                        return out; // LZO1X EOF marker
                    dist += 0x4000;
                    if (!copyMatch(dist, t + 2))
                        return std::nullopt;
                } else {
                    if (!need(1))
                        return std::nullopt;
                    const std::size_t dist = 1 + (t >> 2) + (static_cast<std::size_t>(src[ip++]) << 2);
                    if (!copyMatch(dist, 2))
                        return std::nullopt;
                }

                if (ip < 2)
                    return std::nullopt;
                t = src[ip - 2] & 3;
                if (t == 0) {
                    state = State::Main;
                    break;
                }
                if (!copyLiterals(t) || !need(1))
                    return std::nullopt;
                t = src[ip++];
            }
            continue;
        }

        if (state == State::MatchDone) {
            if (ip < 2)
                return std::nullopt;
            t = src[ip - 2] & 3;
            if (t == 0) {
                state = State::Main;
            } else {
                if (!copyLiterals(t) || !need(1))
                    return std::nullopt;
                t = src[ip++];
                state = State::Match;
            }
        }
    }
}

std::optional<Nmg2Header> parseNmg2Header(std::span<const std::uint8_t> data, std::string* error)
{
    if (data.size() < kNmg2HeaderSize) {
        if (error)
            *error = "NMG2 image smaller than 0x2D4-byte header";
        return std::nullopt;
    }

    Nmg2Header h;
    h.version = readBe16(data.data() + 0);
    h.hdrType = data[2];
    h.hdrFlags = data[3];
    h.hdrField4 = readBe16(data.data() + 4);
    h.hdrChecksum = readBe16(data.data() + 6);
    h.calcHeaderChecksum = onesComplementSum16(data.subspan(8, kNmg2HeaderSize - 8));
    h.numSections = readBe32(data.data() + 0x10);

    const std::uint32_t count = (std::min)(h.numSections, kNmg2MaxSections);
    h.sections.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::size_t off = 0x14 + static_cast<std::size_t>(i) * kNmg2SectionHdrSize;
        if (off + 28 > kNmg2HeaderSize)
            break;
        Nmg2Section s;
        s.index = i;
        std::memcpy(s.nameRaw, data.data() + off, 4);
        s.name.resize(4);
        for (int j = 0; j < 4; ++j)
            s.name[static_cast<std::size_t>(j)] = (s.nameRaw[j] >= 0x20 && s.nameRaw[j] <= 0x7E)
                                                      ? static_cast<char>(s.nameRaw[j])
                                                      : '?';
        s.offset = readBe32(data.data() + off + 4);
        s.usize = readBe32(data.data() + off + 8);
        s.addr = readBe32(data.data() + off + 12);
        s.uchks = readBe32(data.data() + off + 16);
        s.csize = readBe32(data.data() + off + 20);
        s.cchks = readBe32(data.data() + off + 24);
        h.sections.push_back(std::move(s));
    }
    return h;
}

Nmg2Verification verifyNmg2Image(std::span<const std::uint8_t> data)
{
    Nmg2Verification res;
    std::string parseErr;
    auto hdr = parseNmg2Header(data, &parseErr);
    if (!hdr) {
        res.errors.push_back(parseErr);
        return res;
    }
    res.header = std::move(*hdr);

    if (res.header.hdrType != 1)
        res.errors.push_back("Header type error: expected 1");
    if (res.header.hdrChecksum != res.header.calcHeaderChecksum)
        res.errors.push_back("Header checksum mismatch");
    if (res.header.numSections < 1 || res.header.numSections > kNmg2MaxSections)
        res.errors.push_back("Section count out of range (must be 1..16)");

    bool hasCode = false;
    for (const auto& s : res.header.sections) {
        if (s.name == "CODE")
            hasCode = true;

        bool printable = true;
        for (const std::uint8_t b : s.nameRaw)
            if (b < 0x20 || b > 0x7E)
                printable = false;
        if (!printable)
            res.errors.push_back("Section " + s.name + ": non-printable section name");

        if (s.offset > kNmg2MaxOsSize)
            res.errors.push_back("Section " + s.name + ": offset exceeds max OS size");
        if (s.usize > kNmg2MaxOsSize || s.csize > kNmg2MaxOsSize)
            res.errors.push_back("Section " + s.name + ": size exceeds max OS size");

        const std::uint64_t end = static_cast<std::uint64_t>(s.addr) + s.usize;
        const bool inDram = (s.addr >= kColdfireDramMin && end <= kColdfireDramMax);
        const bool inSram = (s.addr >= kColdfireSramMin && end <= kColdfireSramMax);
        if (s.addr != 0 && !inDram && !inSram)
            res.errors.push_back("Section " + s.name + ": target address outside ColdFire DRAM/SRAM bounds");

        std::vector<std::uint8_t> raw;
        if (s.csize > 0) {
            if (static_cast<std::uint64_t>(s.offset) + s.csize > data.size()) {
                res.errors.push_back("Section " + s.name + ": truncated compressed payload");
                continue;
            }
            const auto payload = data.subspan(s.offset, s.csize);
            if (onesComplementSum32(payload) != s.cchks)
                res.errors.push_back("Section " + s.name + ": compressed checksum mismatch");
            auto dec = lzo1xDecompress(payload, kNmg2MaxOsSize);
            if (!dec) {
                res.errors.push_back("Section " + s.name + ": LZO1X decompression failed");
                continue;
            }
            raw = std::move(*dec);
        } else {
            if (static_cast<std::uint64_t>(s.offset) + s.usize > data.size()) {
                res.errors.push_back("Section " + s.name + ": truncated raw payload");
                continue;
            }
            const auto payload = data.subspan(s.offset, s.usize);
            raw.assign(payload.begin(), payload.end());
        }

        if (raw.size() != s.usize)
            res.errors.push_back("Section " + s.name + ": decompressed size mismatch");
        if (onesComplementSum32(raw) != s.uchks)
            res.errors.push_back("Section " + s.name + ": uncompressed checksum mismatch");
    }

    if (!hasCode)
        res.errors.push_back("Missing required 'CODE' section");

    res.ok = res.errors.empty();
    return res;
}

} // namespace g2::flash
