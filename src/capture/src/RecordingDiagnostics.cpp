// 实现诊断画面和 CSV 的共同规则。录像线程可直接复用，
// 离线测试也可以不连接相机就检查像素、状态和值缺失时的表现。
#include "RecordingDiagnostics.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <ostream>
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace dart::recording {
namespace {

const char *observationLabel(FrameObservation observation) {
    switch (observation) {
        case FrameObservation::Observed: return "OBSERVED";
        case FrameObservation::NotObserved: return "NOT OBSERVED";
        case FrameObservation::Unavailable: return "NO MEASUREMENT";
    }
    return "NO MEASUREMENT";
}

// CSV 文本中的逗号、引号或换行要转义，拒绝原因不能破坏表格结构。
void writeCsvText(std::ostream &output, std::string_view text) {
    if (text.find_first_of(",\"\r\n") == std::string_view::npos) {
        output << text;
        return;
    }
    output << '"';
    for (const char character : text) {
        if (character == '"') output << '"';
        output << character;
    }
    output << '"';
}

void writeMilliseconds(std::ostream &output, const std::optional<std::chrono::microseconds> &value) {
    if (value) output << std::fixed << std::setprecision(3) << value->count() / 1000.0;
}

}

cv::Mat drawRecordingDiagnostics(const cv::Mat &source, const FrameDiagnostics &frame,
                                 int mode, std::chrono::milliseconds elapsed) {
    if (source.empty() || source.dims != 2 || source.type() != CV_8UC3) {
        throw std::invalid_argument("Diagnostic overlay requires a non-empty BGR8 frame");
    }
    cv::Mat annotated = source.clone();
    const cv::Rect image_bounds(0, 0, annotated.cols, annotated.rows);
    const cv::Scalar region_color(255, 190, 40);
    const cv::Scalar center_color(230, 230, 230);
    const cv::Scalar light_color(30, 235, 255);
    // 先铺提示条背景，避免遮住靠近画面上边缘的检测区域或灯心。
    cv::rectangle(annotated, cv::Rect(0, 0, annotated.cols, std::min(58, annotated.rows)),
                  cv::Scalar(24, 24, 24), cv::FILLED);
    if (frame.detection_region) {
        const cv::Rect visible_region = *frame.detection_region & image_bounds;
        if (!visible_region.empty()) cv::rectangle(annotated, visible_region, region_color, 1);
    }
    const cv::Point image_center(annotated.cols / 2, annotated.rows / 2);
    cv::drawMarker(annotated, image_center, center_color, cv::MARKER_CROSS, 17, 1);
    if (frame.observation == FrameObservation::Observed && frame.light_center
            && image_bounds.contains(*frame.light_center)) {
        // 未观测到时不画标记，即使调用方意外携带了上帧坐标。
        cv::drawMarker(annotated, *frame.light_center, light_color, cv::MARKER_TILTED_CROSS, 13, 2);
    }

    // OpenCV 内置字体使用 ASCII；不引入字体、GUI 或额外运行库。
    const std::string label = "t=" + std::to_string(elapsed.count()) + " ms | mode="
                              + std::to_string(mode) + " | " + observationLabel(frame.observation);
    cv::putText(annotated, label, cv::Point(8, 23), cv::FONT_HERSHEY_SIMPLEX, 0.60,
                center_color, 1, cv::LINE_AA);
    cv::putText(annotated, "ROI", cv::Point(8, 46), cv::FONT_HERSHEY_SIMPLEX, 0.46, region_color, 1, cv::LINE_AA);
    cv::putText(annotated, "IMAGE CENTER", cv::Point(70, 46), cv::FONT_HERSHEY_SIMPLEX, 0.46, center_color, 1, cv::LINE_AA);
    cv::putText(annotated, "LIGHT CENTER", cv::Point(220, 46), cv::FONT_HERSHEY_SIMPLEX, 0.46, light_color, 1, cv::LINE_AA);
    return annotated;
}

void writeDiagnosticHeader(std::ostream &output) {
    output << "frame_id,elapsed_ms,mode,observation,confidence,rejection_reason,frame_age_ms,"
              "processing_ms,video_written,video_frame_index,write_status\n";
}

void writeDiagnosticRow(std::ostream &output, const DiagnosticRow &row, bool recording_published) {
    const auto &frame = row.frame;
    const bool written = recording_published && row.disposition == FrameDisposition::Accepted
                         && row.frame_index.has_value();
    std::ostringstream line;
    line.imbue(std::locale::classic());
    line << frame.frame_id << ',' << row.elapsed.count() << ',' << row.mode << ','
         << observationLabel(frame.observation) << ',';
    if (frame.confidence && std::isfinite(*frame.confidence)) line << *frame.confidence;
    line << ',';
    writeCsvText(line, frame.rejection_reason);
    line << ',';
    writeMilliseconds(line, frame.frame_age);
    line << ',';
    writeMilliseconds(line, frame.processing_time);
    line << ',' << (written ? '1' : '0') << ',';
    if (written) line << *row.frame_index;
    line << ',' << (written ? "written" : row.disposition == FrameDisposition::Skipped ? "skipped" : "failed") << '\n';
    output << line.str();
}

}
