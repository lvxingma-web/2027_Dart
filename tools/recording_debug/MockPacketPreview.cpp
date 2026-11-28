// 实现 MockPacketPreview.hpp；这里的 CRC 仅定义模拟样例，不能用于实际电控协议。
#include "MockPacketPreview.hpp"

#include <string_view>

namespace dart::recording::debug {
namespace {

// 模拟帧为双字节标记、字段数、三个显示字段、CRC8、两字节 CRC16。
constexpr std::size_t fields_start = 3;
constexpr std::size_t crc8_index = 6;
constexpr std::size_t crc16_index = 7;
constexpr std::chrono::seconds demo_interval{2};

struct FieldName {
    std::uint8_t value;
    std::string_view label;
};

// 名字只用于离线预览；保留数字可以和样例中的原始字段直接对照。
constexpr FieldName mode_names[]{
    {DART_MOCK_MODE_CALIBRATION, "CALIBRATION"},
    {DART_MOCK_MODE_AIM_RECORD, "AIM + REC"},
    {DART_MOCK_MODE_RECORD_ONLY, "REC ONLY"}
};
constexpr FieldName number_names[]{
    {DART_MOCK_NUMBER_NONE, "NO DART"},
    {DART_MOCK_NUMBER_ONE, "DART 1"},
    {DART_MOCK_NUMBER_TWO, "DART 2"},
    {DART_MOCK_NUMBER_THREE, "DART 3"},
    {DART_MOCK_NUMBER_FOUR, "DART 4"}
};
constexpr FieldName target_names[]{
    {DART_MOCK_TARGET_NONE, "NO TARGET"},
    {DART_MOCK_TARGET_OUTPOST, "OUTPOST"},
    {DART_MOCK_TARGET_BASE_FIXED, "BASE FIXED"},
    {DART_MOCK_TARGET_BASE_RANDOM, "BASE RANDOM"}
};
constexpr FieldName reply_status_names[]{
    {DART_MOCK_REPLY_STATUS_NO_TARGET, "NO TARGET"},
    {DART_MOCK_REPLY_STATUS_TARGET_REPORTED, "TARGET REPORTED"}
};

std::string formatNamedField(std::string_view field, std::uint8_t value, std::span<const FieldName> names) {
    std::string_view label = "UNKNOWN";
    for (const auto &name : names) {
        if (name.value == value) {
            label = name.label;
            break;
        }
    }
    return std::string(field) + ": " + std::string(label) + " (" + std::to_string(value) + ')';
}

std::uint8_t mockCrc8(std::span<const std::uint8_t> bytes) noexcept {
    // 这个演示使用多项式 0x07、初始值 0；不沿用真实设备的配置。
    std::uint8_t remainder = 0;
    for (const auto byte : bytes) {
        remainder ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            const auto polynomial = (remainder & 0x80) ? 0x07 : 0;
            remainder = static_cast<std::uint8_t>((remainder << 1) ^ polynomial);
        }
    }
    return remainder;
}

std::uint16_t mockCrc16(std::span<const std::uint8_t> bytes) noexcept {
    std::uint16_t remainder = 0xffff;
    for (const auto byte : bytes) {
        remainder ^= static_cast<std::uint16_t>(byte) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            const auto polynomial = (remainder & 0x8000) ? 0x1021 : 0;
            remainder = static_cast<std::uint16_t>((remainder << 1) ^ polynomial);
        }
    }
    return remainder;
}

}

MockPacketResult checkMockPacket(std::span<const std::uint8_t> frame) noexcept {
    if (frame.size() != first_mock_packet.size() || frame[0] != 0x44 || frame[1] != 0x4d || frame[2] != 3) {
        return {MockPacketStatus::FrameError, std::nullopt};
    }
    const auto stored_crc16 = (static_cast<std::uint16_t>(frame[crc16_index]) << 8)
                              | frame[crc16_index + 1];
    if (mockCrc8(frame.first(crc8_index)) != frame[crc8_index]
            || mockCrc16(frame.first(crc16_index)) != stored_crc16) {
        // 两种错误统一对外报 CRC 错误，不显示坏包里的字段。
        return {MockPacketStatus::CrcError, std::nullopt};
    }

    return {MockPacketStatus::Accepted, MockPacketFields{
            frame[fields_start], frame[fields_start + 1], frame[fields_start + 2]}};
}

std::array<std::string, 3> formatMockPacketFields(const MockPacketFields &fields) {
    return {formatNamedField("mode", fields.mode, mode_names),
            formatNamedField("dart_number", fields.dart_number, number_names),
            formatNamedField("target", fields.target, target_names)};
}

std::array<std::string, 3> mockPacketPreviewLines(std::chrono::milliseconds elapsed) {
    // 一次性时间线：前两秒正常，再两秒坏包，随后停在最后的正常包。
    const auto &sample = elapsed < demo_interval ? first_mock_packet
                         : elapsed < 2 * demo_interval ? bad_mock_packet : last_mock_packet;
    const auto result = checkMockPacket(sample);
    if (!result.fields) return {"mode: --", "dart_number: --", "target: --"};
    return formatMockPacketFields(*result.fields);
}

std::array<std::string, 2> mockReplyPreviewLines(std::uint8_t status) {
    return {"yaw_error: 0", formatNamedField("target_status", status, reply_status_names)};
}

}
