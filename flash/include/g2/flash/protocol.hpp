// Nord Modular G2 USB Update Mode & Firmware Probe protocol helpers.
// Matches Clavia Nord Modular G2 Updater v1.62 and BOOT_128.bin (Boot OTP v0.28).
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace g2::flash {

inline constexpr std::uint16_t kClaviaVid = 0x0FFC;
inline constexpr std::uint16_t kNordG2Pid = 0x0002;
inline constexpr std::uint8_t kEpIntIn = 0x81;
inline constexpr std::uint8_t kEpBulkIn = 0x82;
inline constexpr std::uint8_t kEpBulkOut = 0x03;
inline constexpr std::uint8_t kG2Family = 0x0A;
inline constexpr std::size_t kFlashChunkSize = 0x4000; // 16,384 bytes per 0x0B packet

enum class DeviceMode : std::uint8_t {
    NormalOs = 0,
    UpdateBoot = 1,
    TestMode = 2,
    Unknown = 0xFF,
};

struct ProbeInfo {
    std::uint8_t family = 0;
    std::uint8_t modelId = 0;
    std::string modelName;
    DeviceMode mode = DeviceMode::Unknown;
    std::string modeName;
    std::uint16_t bootVersion = 0;
    std::uint16_t osVersion = 0;
    std::uint16_t protoVersion = 0;
    std::optional<std::uint32_t> serial;
    std::optional<std::uint16_t> hwInfo;
    std::optional<std::uint16_t> osBuild;

    bool inUpdateMode() const { return mode == DeviceMode::UpdateBoot; }
    std::string bootVersionString() const;
    std::string osVersionString() const;
};

struct StatusReply {
    std::uint8_t errorFlag = 0;
    std::string text;
};

struct UpgradeCheck {
    bool allowed = true;
    std::string reason;
};

// Formats a G2 version word (e.g. 0x00A2 -> "1.62", 0x00C8 -> "2.00", 0xFFFF -> "No OS").
std::string formatVersionWord(std::uint16_t version);

// CRC-16-CCITT (poly 0x1021, init 0x0000) matching Updater @ 0x58fa & BOOT @ 0x379e.
std::uint16_t crc16Ccitt(std::span<const std::uint8_t> data);

// Frames Host->G2 Bulk OUT payload as [u16_be total_len][payload][u16_be crc16_ccitt].
std::vector<std::uint8_t> frameUsbPacket(std::span<const std::uint8_t> payload);

// Verifies trailing CRC-16-CCITT on a G2->Host Bulk IN message.
bool verifyRxCrc(std::span<const std::uint8_t> raw);

// Parses 0x80 device info reply (Clavia Updater @ 0x6b92 & BOOT @ 0x164a).
std::optional<ProbeInfo> parseProbeReply(std::span<const std::uint8_t> msg);

// Parses 0x81 status/error reply (BOOT @ 0x1318 & Updater @ 0x6eb4).
std::optional<StatusReply> parseStatusReply(std::span<const std::uint8_t> msg);

// Parses 0x82 progress reply (BOOT @ 0x14f6 & Updater @ 0x6f2a).
std::optional<std::uint16_t> parseProgressReply(std::span<const std::uint8_t> msg);

// Enforces verified hardware upgrade rules (e.g. v1.40 must upgrade to stock v1.62
// before flashing augmented v2.00 firmware).
UpgradeCheck checkUpgradeSafety(std::uint16_t currentOsVersion, std::uint16_t targetOsVersion);

} // namespace g2::flash
