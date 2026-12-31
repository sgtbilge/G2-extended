#include "g2/flash/protocol.hpp"

#include <array>
#include <cstdio>

namespace g2::flash {
namespace {

constexpr std::array<std::uint16_t, 256> makeCrc16Table()
{
    std::array<std::uint16_t, 256> tbl{};
    for (std::size_t i = 0; i < 256; ++i) {
        std::uint16_t c = static_cast<std::uint16_t>(i << 8);
        for (int bit = 0; bit < 8; ++bit)
            c = (c & 0x8000u) ? static_cast<std::uint16_t>((c << 1) ^ 0x1021u)
                              : static_cast<std::uint16_t>(c << 1);
        tbl[i] = c;
    }
    return tbl;
}

constexpr auto kCrc16Table = makeCrc16Table();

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

std::string modelNameFor(std::uint8_t family, std::uint8_t modelId)
{
    if (family != kG2Family)
        return "Non-G2 Clavia device";
    switch (modelId) {
    case 0: return "Nord Modular G2";
    case 1: return "Nord Modular G2X";
    case 2: return "Nord Modular G2 Rack";
    case 3: return "Nord Modular G2 Engine";
    default: return "Unknown Nord Modular G2";
    }
}

std::string modeNameFor(DeviceMode mode)
{
    switch (mode) {
    case DeviceMode::NormalOs: return "Normal OS Mode";
    case DeviceMode::UpdateBoot: return "Update/Boot Mode";
    case DeviceMode::TestMode: return "Test Mode";
    case DeviceMode::Unknown: return "Unknown Mode";
    }
    return "Unknown Mode";
}

} // namespace

std::string formatVersionWord(std::uint16_t version)
{
    if (version == 0xFFFFu)
        return "No OS";
    char buf[16];
    std::snprintf(buf, sizeof buf, "%u.%02u",
                  static_cast<unsigned>(version / 100u),
                  static_cast<unsigned>(version % 100u));
    return buf;
}

std::string ProbeInfo::bootVersionString() const { return formatVersionWord(bootVersion); }
std::string ProbeInfo::osVersionString() const { return formatVersionWord(osVersion); }

std::uint16_t crc16Ccitt(std::span<const std::uint8_t> data)
{
    std::uint16_t crc = 0;
    for (const std::uint8_t b : data)
        crc = static_cast<std::uint16_t>((crc << 8) ^ kCrc16Table[((crc >> 8) ^ b) & 0xFFu]);
    return crc;
}

std::vector<std::uint8_t> frameUsbPacket(std::span<const std::uint8_t> payload)
{
    const std::uint16_t crc = crc16Ccitt(payload);
    const std::uint16_t totalLen = static_cast<std::uint16_t>(payload.size() + 4);
    std::vector<std::uint8_t> out;
    out.reserve(totalLen);
    out.push_back(static_cast<std::uint8_t>((totalLen >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(totalLen & 0xFFu));
    out.insert(out.end(), payload.begin(), payload.end());
    out.push_back(static_cast<std::uint8_t>((crc >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(crc & 0xFFu));
    return out;
}

bool verifyRxCrc(std::span<const std::uint8_t> raw)
{
    if (raw.size() < 3)
        return false;
    const std::uint16_t expected = readBe16(raw.data() + raw.size() - 2);
    return crc16Ccitt(raw.subspan(0, raw.size() - 2)) == expected;
}

std::optional<ProbeInfo> parseProbeReply(std::span<const std::uint8_t> msg)
{
    if (msg.size() < 10 || msg[0] != 0x80)
        return std::nullopt;
    ProbeInfo info;
    info.family = msg[1];
    info.modelId = msg[2];
    info.modelName = modelNameFor(info.family, info.modelId);
    switch (msg[3]) {
    case 0: info.mode = DeviceMode::NormalOs; break;
    case 1: info.mode = DeviceMode::UpdateBoot; break;
    case 2: info.mode = DeviceMode::TestMode; break;
    default: info.mode = DeviceMode::Unknown; break;
    }
    info.modeName = modeNameFor(info.mode);
    info.bootVersion = readBe16(msg.data() + 4);
    info.osVersion = readBe16(msg.data() + 6);
    info.protoVersion = readBe16(msg.data() + 8);
    if (msg.size() >= 0x1E)
        info.serial = readBe32(msg.data() + 0x1A);
    if (msg.size() >= 0x20)
        info.hwInfo = readBe16(msg.data() + 0x1E);
    if (msg.size() >= 0x22)
        info.osBuild = readBe16(msg.data() + 0x20);
    return info;
}

std::optional<StatusReply> parseStatusReply(std::span<const std::uint8_t> msg)
{
    if (msg.size() < 2 || msg[0] != 0x81)
        return std::nullopt;
    StatusReply r;
    r.errorFlag = msg[1];
    const std::size_t textEnd = msg.size() > 4 ? msg.size() - 2 : msg.size();
    for (std::size_t i = 2; i < textEnd && msg[i] != 0; ++i)
        r.text.push_back(static_cast<char>(msg[i]));
    return r;
}

std::optional<std::uint16_t> parseProgressReply(std::span<const std::uint8_t> msg)
{
    if (msg.size() < 4 || msg[0] != 0x82)
        return std::nullopt;
    return readBe16(msg.data() + 2);
}

UpgradeCheck checkUpgradeSafety(std::uint16_t currentOsVersion, std::uint16_t targetOsVersion)
{
    // Verified on real G2X hardware: synths running OS v1.40 (or older) must be
    // updated to stock OS v1.62 first before flashing augmented v2.00+ firmware.
    if (currentOsVersion != 0xFFFFu && currentOsVersion < 162u && targetOsVersion >= 200u) {
        return {false,
                "Synth is running OS v" + formatVersionWord(currentOsVersion)
                    + ". Upgrade to stock OS v1.62 first before flashing v"
                    + formatVersionWord(targetOsVersion) + "."};
    }
    return {true, {}};
}

} // namespace g2::flash
