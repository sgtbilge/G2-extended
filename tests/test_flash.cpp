#include <catch2/catch_test_macros.hpp>

#include "g2/flash/nmg2.hpp"
#include "g2/flash/protocol.hpp"

#include <cstring>
#include <vector>

using namespace g2::flash;

namespace {

void writeBe16(std::vector<std::uint8_t>& buf, std::size_t off, std::uint16_t v)
{
    buf[off] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    buf[off + 1] = static_cast<std::uint8_t>(v & 0xFFu);
}

void writeBe32(std::vector<std::uint8_t>& buf, std::size_t off, std::uint32_t v)
{
    buf[off] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
    buf[off + 1] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    buf[off + 2] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    buf[off + 3] = static_cast<std::uint8_t>(v & 0xFFu);
}

// Builds a minimal BOOT_128.bin-valid synthetic NMG2 image with a single raw or
// LZO1X-compressed CODE section.
std::vector<std::uint8_t> makeSyntheticNmg2(
    std::uint16_t version,
    std::uint32_t loadAddr,
    const std::vector<std::uint8_t>& rawCode,
    const std::vector<std::uint8_t>& compressedCode = {})
{
    std::vector<std::uint8_t> img(kNmg2HeaderSize, 0);
    writeBe16(img, 0, version);
    img[2] = 1; // hdrType = 1
    writeBe32(img, 0x10, 1); // 1 section

    const std::size_t secOff = 0x14;
    std::memcpy(img.data() + secOff, "CODE", 4);
    const std::uint32_t payloadOff = static_cast<std::uint32_t>(kNmg2HeaderSize);
    writeBe32(img, secOff + 4, payloadOff);
    writeBe32(img, secOff + 8, static_cast<std::uint32_t>(rawCode.size()));
    writeBe32(img, secOff + 12, loadAddr);
    writeBe32(img, secOff + 16, onesComplementSum32(rawCode));

    if (!compressedCode.empty()) {
        writeBe32(img, secOff + 20, static_cast<std::uint32_t>(compressedCode.size()));
        writeBe32(img, secOff + 24, onesComplementSum32(compressedCode));
        img.insert(img.end(), compressedCode.begin(), compressedCode.end());
    } else {
        writeBe32(img, secOff + 20, 0);
        writeBe32(img, secOff + 24, 0);
        img.insert(img.end(), rawCode.begin(), rawCode.end());
    }

    const std::uint16_t hdrChks = onesComplementSum16({img.data() + 8, kNmg2HeaderSize - 8});
    writeBe16(img, 6, hdrChks);
    return img;
}

} // namespace

TEST_CASE("flash protocol: CRC-16-CCITT framing and RX verification")
{
    const std::vector<std::uint8_t> probeReq{0x80};
    const auto framed = frameUsbPacket(probeReq);
    REQUIRE(framed.size() == 5);
    CHECK(framed[0] == 0x00);
    CHECK(framed[1] == 0x05);
    CHECK(framed[2] == 0x80);

    // Strip length prefix: [payload][crc16] should verify with verifyRxCrc.
    const std::span<const std::uint8_t> rxView(framed.data() + 2, framed.size() - 2);
    CHECK(verifyRxCrc(rxView));

    auto corrupted = framed;
    corrupted.back() ^= 0x01;
    CHECK_FALSE(verifyRxCrc({corrupted.data() + 2, corrupted.size() - 2}));
}

TEST_CASE("flash protocol: 0x80 probe reply parsing and upgrade safety guard")
{
    std::vector<std::uint8_t> reply(0x24, 0);
    reply[0] = 0x80;
    reply[1] = kG2Family;
    reply[2] = 1; // G2X
    reply[3] = 0; // Normal OS Mode
    writeBe16(reply, 4, 28);   // Boot OTP v0.28
    writeBe16(reply, 6, 200);  // OS v2.00
    writeBe16(reply, 8, 1);    // proto
    writeBe32(reply, 0x1A, 0x12345678u);

    const auto info = parseProbeReply(reply);
    REQUIRE(info);
    CHECK(info->modelName == "Nord Modular G2X");
    CHECK(info->mode == DeviceMode::NormalOs);
    CHECK_FALSE(info->inUpdateMode());
    CHECK(info->bootVersionString() == "0.28");
    CHECK(info->osVersionString() == "2.00");
    REQUIRE(info->serial);
    CHECK(*info->serial == 0x12345678u);

    // Safety guard: v1.40 -> v2.00 must be blocked; v1.40 -> v1.62 and v1.62 -> v2.00 allowed.
    CHECK_FALSE(checkUpgradeSafety(140, 200).allowed);
    CHECK(checkUpgradeSafety(140, 162).allowed);
    CHECK(checkUpgradeSafety(162, 200).allowed);
    CHECK(checkUpgradeSafety(0xFFFFu, 200).allowed);
}

TEST_CASE("flash nmg2: LZO1X decompression handles literal runs and matches")
{
    // First literal run of 5 bytes ("ABCDE"): t = 17 + 5 = 22 (0x16), then "ABCDE",
    // followed by M2 match (t = 0x40 -> dist = 1, len = 3 -> repeats 'E' 3 times? wait:
    // t = 0x40: dist = 1 + ((0x40>>2)&7) + (0<<3) = 1, len = (0x40>>5) - 1 + 2 = 3),
    // followed by EOF marker 0x11 0x00 0x00.
    const std::vector<std::uint8_t> lzo{
        22, 'A', 'B', 'C', 'D', 'E',
        0x40, 0x00, // match dist=1, len=3 ('E','E','E'), trailing literals = 0
        0x11, 0x00, 0x00 // EOF
    };
    const auto dec = lzo1xDecompress(lzo);
    REQUIRE(dec);
    CHECK(std::string(dec->begin(), dec->end()) == "ABCDEEEE");

    // Truncated stream fails safely.
    const std::vector<std::uint8_t> truncated{22, 'A', 'B'};
    CHECK_FALSE(lzo1xDecompress(truncated));
}

TEST_CASE("flash nmg2: BOOT_128.bin verifier accepts valid images and catches corruption")
{
    const std::vector<std::uint8_t> rawCode{'A', 'B', 'C', 'D', 'E', 'E', 'E', 'E'};
    const std::vector<std::uint8_t> lzoCode{
        22, 'A', 'B', 'C', 'D', 'E',
        0x40, 0x00,
        0x11, 0x00, 0x00
    };

    // Valid raw image
    auto rawImg = makeSyntheticNmg2(0x00C8, kColdfireDramMin, rawCode);
    auto vRaw = verifyNmg2Image(rawImg);
    CHECK(vRaw.ok);
    CHECK(vRaw.errors.empty());
    CHECK(vRaw.header.version == 200);

    // Valid LZO1X-compressed image
    auto lzoImg = makeSyntheticNmg2(0x00A2, kColdfireDramMin, rawCode, lzoCode);
    auto vLzo = verifyNmg2Image(lzoImg);
    CHECK(vLzo.ok);
    CHECK(vLzo.header.version == 162);

    // Corrupt header checksum
    auto badHdr = rawImg;
    badHdr[6] ^= 0xFF;
    CHECK_FALSE(verifyNmg2Image(badHdr).ok);

    // Out-of-bounds ColdFire DRAM address
    auto badAddr = makeSyntheticNmg2(0x00C8, 0x303C0000, rawCode);
    CHECK_FALSE(verifyNmg2Image(badAddr).ok);

    // Corrupt payload byte
    auto badPayload = lzoImg;
    badPayload.back() ^= 0xFF;
    CHECK_FALSE(verifyNmg2Image(badPayload).ok);
}
