// Phase 3 的逐帧诊断接口：RecordingWriter 使用它绘制录像副本，
// 并把该帧的观测结果与最终写入结果记录到同名 CSV。
// 这里只接收调用方已有的观测，不执行检测，也不读取控制回包。
#ifndef RECORDING_DIAGNOSTICS_HPP_
#define RECORDING_DIAGNOSTICS_HPP_

#include <opencv2/core/types.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>

namespace cv { class Mat; }

namespace dart::recording {

enum class FrameObservation {
    Unavailable, // 本帧没有可用的检测结果，不等于检测过但没看到。
    NotObserved,
    Observed
};

struct FrameDiagnostics {
    std::uint64_t frame_id = 0; // 采集帧编号，丢掉录像帧也不重复使用旧编号。
    FrameObservation observation = FrameObservation::Unavailable;
    std::optional<cv::Rect> detection_region; // 本帧检测区域，使用图像像素坐标。
    std::optional<cv::Point> light_center;   // 只用于本帧已观测到的灯心。
    std::optional<double> confidence;
    std::string rejection_reason;
    std::optional<std::chrono::microseconds> frame_age;       // 从采集到消费的时间。
    std::optional<std::chrono::microseconds> processing_time; // 被记录阶段的处理耗时。
};

enum class FrameDisposition { Failed, Skipped, Accepted };

struct DiagnosticRow {
    FrameDiagnostics frame;
    std::chrono::milliseconds elapsed; // 从程序启动算起，不是卷内时间。
    int mode;                          // 来自录像会话当前的模式。
    FrameDisposition disposition = FrameDisposition::Failed;
    std::optional<std::size_t> frame_index; // 卷内帧号从 0 开始，成品发布后才有效。
};

// 返回新的 BGR 图像，不改动采集帧。mode、elapsed 由录像会话提供，避免与 CSV 不一致。
cv::Mat drawRecordingDiagnostics(const cv::Mat &source, const FrameDiagnostics &frame,
                                 int mode, std::chrono::milliseconds elapsed);
void writeDiagnosticHeader(std::ostream &output);
// recording_published 为 false 时，已接受但未发布的帧不能报写入成功。
void writeDiagnosticRow(std::ostream &output, const DiagnosticRow &row, bool recording_published);

}

#endif
