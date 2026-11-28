// Phase 5 自动验收。用固定模拟字节检查 CRC 和预览的三行文本，不依赖 OpenCV。
#include "MockPacketPreview.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>

namespace {

using namespace dart::recording::debug;
using namespace std::chrono_literals;

void require(bool condition, const char *description) {
    if (!condition) throw std::runtime_error(description);
}

void expectReject(std::span<const std::uint8_t> frame, MockPacketStatus expected) {
    const auto result = checkMockPacket(frame);
    require(result.status == expected && !result.fields, "坏包未正确拒绝，或错误地提供了字段值");
}

void testValid() {
    const auto result = checkMockPacket(first_mock_packet);
    const MockPacketFields expected{DART_MOCK_MODE_AIM_RECORD, DART_MOCK_NUMBER_ONE, DART_MOCK_TARGET_OUTPOST};
    require(result.status == MockPacketStatus::Accepted && result.fields == expected,
            "正常包未通过，或者解析出的字段值不一致");
    // 所有校验值都正确；这项防止引入本期未约定的业务字段范围限制。
    const MockPacketBytes unchecked_values{0x44, 0x4d, 0x03, 9, 250, 220, 0x62, 0xec, 0x2f};
    require(checkMockPacket(unchecked_values).fields == MockPacketFields{9, 250, 220},
            "本期不校验字段取值");
    std::cout << "PASS: 正常模拟包通过，字段值可读\n";
}

void testFormat() {
    std::array<std::uint8_t, 10> too_long{};
    std::copy(first_mock_packet.begin(), first_mock_packet.end(), too_long.begin());
    // 错误帧头/声明长度的样例有正确 CRC，只用于验证格式检查。
    const MockPacketBytes bad_header{0x44, 0x51, 0x03, 1, 1, 1, 0x09, 0xd5, 0x9e};
    const MockPacketBytes bad_payload_count{0x44, 0x4d, 0x04, 1, 1, 1, 0xcf, 0x1a, 0xa7};
    expectReject(std::span(first_mock_packet).first(8), MockPacketStatus::FrameError);
    expectReject(too_long, MockPacketStatus::FrameError);
    expectReject(bad_header, MockPacketStatus::FrameError);
    expectReject(bad_payload_count, MockPacketStatus::FrameError);
    std::cout << "PASS: 长度或帧头不符的样例已拒绝\n";
}

void testCrc() {
    // 第一条只损坏 CRC8、保留匹配的 CRC16；第二条只损坏 CRC16。
    const MockPacketBytes first_crc_invalid{0x44, 0x4d, 0x03, 1, 1, 1, 0xac, 0x21, 0xb6};
    expectReject(first_crc_invalid, MockPacketStatus::CrcError);
    expectReject(bad_mock_packet, MockPacketStatus::CrcError);
    std::cout << "PASS: CRC 错误样例均已拒绝\n";
}

void testPreview() {
    using Lines = std::array<std::string, 3>;
    const Lines first{"mode: AIM + REC (1)", "dart_number: DART 1 (1)", "target: OUTPOST (1)"};
    const Lines invalid{"mode: --", "dart_number: --", "target: --"};
    const Lines last{"mode: REC ONLY (2)", "dart_number: DART 4 (4)", "target: BASE FIXED (2)"};
    require(mockPacketPreviewLines(0ms) == first && mockPacketPreviewLines(1999ms) == first,
            "第一条正常包显示不正确");
    require(mockPacketPreviewLines(2000ms) == invalid && mockPacketPreviewLines(3999ms) == invalid,
            "坏包没有清空三个字段");
    require(mockPacketPreviewLines(4000ms) == last && mockPacketPreviewLines(10000ms) == last,
            "坏包影响了后续正常包，或演示自动重启");
    std::cout << "PASS: 正常 → 坏包 → 正常；预览只显示约定的三项\n";
    for (const auto &sample : {first, invalid, last}) {
        std::cout << "  " << sample[0] << " | " << sample[1] << " | " << sample[2] << '\n';
    }
}

void testFieldNames() {
    using Lines = std::array<std::string, 3>;
    const auto calibration = formatMockPacketFields({
            DART_MOCK_MODE_CALIBRATION, DART_MOCK_NUMBER_NONE, DART_MOCK_TARGET_NONE});
    require(calibration == Lines{"mode: CALIBRATION (0)", "dart_number: NO DART (0)", "target: NO TARGET (0)"},
            "零值的显示名称不正确");
    const auto future_example = formatMockPacketFields({
            DART_MOCK_MODE_RECORD_ONLY, DART_MOCK_NUMBER_TWO, DART_MOCK_TARGET_BASE_RANDOM});
    require(future_example == Lines{"mode: REC ONLY (2)", "dart_number: DART 2 (2)", "target: BASE RANDOM (3)"},
            "已命名字段显示错误");
    const auto unknown = formatMockPacketFields({9, 250, 220});
    require(unknown == Lines{"mode: UNKNOWN (9)", "dart_number: UNKNOWN (250)", "target: UNKNOWN (220)"},
            "未知编号必须原样显示，不能被误认为已知值或坏包");
    std::cout << "PASS: 使用具名字段，保留原编号和未知值\n";
}

void testMockReplyPreview() {
    using Lines = std::array<std::string, 2>;
    const Lines no_target{"yaw_error: 0", "target_status: NO TARGET (0)"};
    const Lines reported{"yaw_error: 0", "target_status: TARGET REPORTED (1)"};
    require(mockReplyPreviewLines() == no_target, "模拟回包默认应显示无目标");
    require(mockReplyPreviewLines(DART_MOCK_REPLY_STATUS_NO_TARGET) == no_target,
            "状态 0 的名字或编号不正确");
    require(mockReplyPreviewLines(DART_MOCK_REPLY_STATUS_TARGET_REPORTED) == reported,
            "状态 1 的名字或编号不正确");
    std::cout << "PASS: 模拟回包可显示 NO TARGET (0) 和 TARGET REPORTED (1)\n";
}

}

int main() {
    try {
        testValid();
        testFormat();
        testCrc();
        testPreview();
        testFieldNames();
        testMockReplyPreview();
    } catch (const std::exception &error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
