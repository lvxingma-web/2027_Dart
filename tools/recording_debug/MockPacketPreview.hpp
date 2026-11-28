// Phase 5 的内置演示包。只供独立预览窗口和离线测试使用，
// 格式与项目真实电控协议不同，不读取设备，也不产生控制或录像指令。
#ifndef RECORDING_DEBUG_MOCK_PACKET_PREVIEW_HPP_
#define RECORDING_DEBUG_MOCK_PACKET_PREVIEW_HPP_

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

// 这些宏只给模拟字段和值命名，不是串口指令，也不参与录像或检测决策。
#define DART_MOCK_MODE_CALIBRATION 0
#define DART_MOCK_MODE_AIM_RECORD 1
#define DART_MOCK_MODE_RECORD_ONLY 2

#define DART_MOCK_NUMBER_NONE 0
#define DART_MOCK_NUMBER_ONE 1
#define DART_MOCK_NUMBER_TWO 2
#define DART_MOCK_NUMBER_THREE 3
#define DART_MOCK_NUMBER_FOUR 4

#define DART_MOCK_TARGET_NONE 0
#define DART_MOCK_TARGET_OUTPOST 1
#define DART_MOCK_TARGET_BASE_FIXED 2
#define DART_MOCK_TARGET_BASE_RANDOM 3

// 独立于接收包的 target 字段，仅用于固定的模拟回包显示。
#define DART_MOCK_REPLY_STATUS_NO_TARGET 0
#define DART_MOCK_REPLY_STATUS_TARGET_REPORTED 1

namespace dart::recording::debug {

struct MockPacketFields {
    std::uint8_t mode;         // 模拟字段，不是 RecorderPump 的录像模式。
    std::uint8_t dart_number;  // 只在预览窗口显示。
    std::uint8_t target;       // 不用于检测、选取或控制。

    bool operator==(const MockPacketFields &other) const = default;
};

enum class MockPacketStatus { Accepted, FrameError, CrcError };

struct MockPacketResult {
    MockPacketStatus status;
    std::optional<MockPacketFields> fields; // 长度、帧头和两个 CRC 均通过后才有值。
};

using MockPacketBytes = std::array<std::uint8_t, 9>;

// 依靠固定字节样例演示，不从串口、录像或文件读取任何数据包。
inline constexpr MockPacketBytes first_mock_packet{0x44, 0x4d, 0x03,
        DART_MOCK_MODE_AIM_RECORD, DART_MOCK_NUMBER_ONE, DART_MOCK_TARGET_OUTPOST, 0xad, 0x31, 0x97};
inline constexpr MockPacketBytes bad_mock_packet{0x44, 0x4d, 0x03,
        DART_MOCK_MODE_AIM_RECORD, DART_MOCK_NUMBER_ONE, DART_MOCK_TARGET_OUTPOST, 0xad, 0x31, 0x96};
inline constexpr MockPacketBytes last_mock_packet{0x44, 0x4d, 0x03,
        DART_MOCK_MODE_RECORD_ONLY, DART_MOCK_NUMBER_FOUR, DART_MOCK_TARGET_BASE_FIXED, 0x58, 0xab, 0x52};

MockPacketResult checkMockPacket(std::span<const std::uint8_t> frame) noexcept;
// 只生成显示文本。没有名字的值仍保留原编号，不在这里新增拒绝规则。
std::array<std::string, 3> formatMockPacketFields(const MockPacketFields &fields);
// 按预览启动后的相对时间返回三行。坏帧用 --，不读取或缓存上一包的字段。
std::array<std::string, 3> mockPacketPreviewLines(std::chrono::milliseconds elapsed);
// 固定的回包显示示例：仅为文本，不编码成数据包、不计算偏差、不发送。
std::array<std::string, 2> mockReplyPreviewLines(
        std::uint8_t status = DART_MOCK_REPLY_STATUS_NO_TARGET);

}

#endif
