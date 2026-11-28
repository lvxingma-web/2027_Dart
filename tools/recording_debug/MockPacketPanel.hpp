// 独立预览用的只读侧栏。MockPacketPreview 提供可验证的文字；
// 这里把它画在新画布上，不改变原帧，也不进入录像写入器。
#ifndef RECORDING_DEBUG_MOCK_PACKET_PANEL_HPP_
#define RECORDING_DEBUG_MOCK_PACKET_PANEL_HPP_

#include "MockPacketPreview.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>

namespace dart::recording::debug {

// reply_status 可由离线样例指定；实际预览默认使用固定的无目标示例。
inline cv::Mat drawMockPacketPanel(const cv::Mat &frame, std::chrono::milliseconds elapsed,
                                   std::uint8_t reply_status = DART_MOCK_REPLY_STATUS_NO_TARGET) {
    constexpr int panel_width = 400;
    constexpr int panel_height = 200;
    cv::Mat preview(std::max(frame.rows, panel_height), frame.cols + panel_width, frame.type(),
                    cv::Scalar(24, 24, 24));
    frame.copyTo(preview(cv::Rect(0, 0, frame.cols, frame.rows)));
    const int panel_left = frame.cols + 16;
    const auto draw_lines = [&](const auto &lines, int baseline) {
        for (const auto &line : lines) {
            cv::putText(preview, std::string(line), cv::Point(panel_left, baseline), cv::FONT_HERSHEY_SIMPLEX,
                        0.58, cv::Scalar(236, 236, 236), 1, cv::LINE_AA);
            baseline += 28;
        }
    };
    draw_lines(mockPacketPreviewLines(elapsed), 28);

    // 分组线和回包标签也画在预览图上，与录像帧无关。
    cv::line(preview, cv::Point(panel_left, 104), cv::Point(preview.cols - 16, 104),
             cv::Scalar(82, 82, 82), 1, cv::LINE_AA);
    cv::putText(preview, "SIMULATED REPLY (NOT SENT)", cv::Point(panel_left, 126), cv::FONT_HERSHEY_SIMPLEX,
                0.46, cv::Scalar(174, 174, 174), 1, cv::LINE_AA);
    draw_lines(mockReplyPreviewLines(reply_status), 154);
    return preview;
}

}

#endif
