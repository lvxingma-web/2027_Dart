// Phase 3 离线验收：用合成灯点验证 RecordingDiagnostics 和 RecordingWriter，
// 保留 MP4 与同名 CSV，供人工核对；不依赖相机、串口或检测算法。
#include "RecordingDiagnostics.hpp"
#include "RecordingWriter.hpp"

#define MCAP_IMPLEMENTATION
#include "mcap/writer.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using dart::recording::DiagnosticRow;
using dart::recording::FrameDiagnostics;
using dart::recording::FrameDisposition;
using dart::recording::FrameObservation;
using dart::recording::FrameWriteResult;
using dart::recording::RecordingSession;
using dart::recording::RecordingWriter;
using dart::recording::drawRecordingDiagnostics;
using dart::recording::writeDiagnosticRow;

const auto wall_start = std::chrono::system_clock::time_point{};
const auto tick_start = RecordingSession::Clock::time_point{} + 10s;

void require(bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}

std::string readText(const fs::path &path) {
    std::ifstream file(path, std::ios::binary);
    require(file.is_open(), "Cannot open CSV: " + path.string());
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::size_t decodedFrames(const fs::path &path) {
    cv::VideoCapture video(path.string());
    require(video.isOpened(), "Cannot open MP4: " + path.string());
    cv::Mat frame;
    std::size_t count = 0;
    while (video.read(frame)) ++count;
    return count;
}

// 使用同一张未作标注的图，确认漏检时不会画出误传的旧灯心。
void testOverlay() {
    const cv::Mat original(180, 320, CV_8UC3, cv::Scalar(0, 0, 0));
    FrameDiagnostics measurement;
    measurement.observation = FrameObservation::Observed;
    measurement.detection_region = cv::Rect(20, 72, 270, 80);
    measurement.light_center = cv::Point(210, 110);
    const auto observed = drawRecordingDiagnostics(original, measurement, 1, 1500ms);
    measurement.observation = FrameObservation::NotObserved;
    const auto missing = drawRecordingDiagnostics(original, measurement, 1, 1500ms);
    require(cv::norm(original, cv::NORM_INF) == 0, "Overlay changed the source frame");
    require(observed.at<cv::Vec3b>(110, 210) != cv::Vec3b(0, 0, 0)
                    && missing.at<cv::Vec3b>(110, 210) == cv::Vec3b(0, 0, 0), "A stale light center was drawn");
    require(missing.at<cv::Vec3b>(90, 160) != cv::Vec3b(0, 0, 0), "Image center marker missing");
    require(missing.at<cv::Vec3b>(72, 20) != cv::Vec3b(0, 0, 0), "Detection region marker missing");
    measurement.observation = FrameObservation::Observed;
    measurement.light_center = cv::Point(300, 5);
    const auto near_top = drawRecordingDiagnostics(original, measurement, 1, 1500ms);
    require(near_top.at<cv::Vec3b>(5, 300) == cv::Vec3b(30, 235, 255),
            "The banner background must not hide a light marker near the top edge");
    std::cout << "PASS: overlay preserves source, region, center and current-frame-only light marker\n";
}

// 观测不可用时留空；CSV 特殊字符要正确转义，未发布的录像不能有帧号。
void testCsvFields() {
    DiagnosticRow row{FrameDiagnostics{}, 120ms, 1, FrameDisposition::Accepted, 3};
    row.frame.frame_id = 8;
    row.frame.rejection_reason = "dim, \"glare\"";
    std::ostringstream fields;
    writeDiagnosticRow(fields, row, false);
    require(fields.str() == "8,120,1,NO MEASUREMENT,,\"dim, \"\"glare\"\"\",,,0,,failed\n",
            "CSV escaping, optional fields or unpublished status is wrong");
    std::cout << "PASS: missing CSV values, escaped text and unpublished frame status\n";
}

// frame_number 是从 0 起算的合成时间线索引；frame_id 从 1 开始更易与 CSV 对照。
void feedDemoFrame(RecordingWriter &writer, int frame_number) {
    const auto captured = tick_start + 125ms * frame_number;
    const bool missing = frame_number >= 11 && frame_number <= 18;
    FrameDiagnostics measurement;
    measurement.frame_id = static_cast<std::uint64_t>(frame_number + 1);
    measurement.observation = missing ? FrameObservation::NotObserved : FrameObservation::Observed;
    measurement.detection_region = cv::Rect(120, 80, 400, 220);
    measurement.frame_age = 4500us;
    measurement.processing_time = 850us;
    cv::Mat image(384, 640, CV_8UC3, cv::Scalar(36, 34, 32));
    if (missing) {
        measurement.rejection_reason = "synthetic no light";
    } else {
        measurement.confidence = 0.82;
        measurement.light_center = cv::Point(170 + (frame_number * 13) % 300, 225);
        cv::circle(image, *measurement.light_center, 14, cv::Scalar(50, 191, 70), cv::FILLED);
    }
    if (frame_number == 20) {
        // 这张帧有观测结果，但模拟写入端来不及编码，把它与漏检区分开。
        require(writer.noteSkippedFrame(captured, measurement), "Could not log simulated dropped frame");
    } else {
        require(writer.writeFrame(image, captured, &measurement) == FrameWriteResult::Accepted,
                "Could not write annotated demo frame");
    }
}

void testVideoAndCsv(const fs::path &root, const fs::path &schema) {
    std::ostringstream events;
    RecordingWriter writer(root, wall_start, tick_start, schema, 8, events, 24);
    require(writer.setMode(1), "Could not enter diagnostics mode 1");
    for (int frame_number = 0; frame_number < 25; ++frame_number) feedDemoFrame(writer, frame_number);
    require(writer.setMode(2), "Could not switch diagnostics mode");
    for (int frame_number = 25; frame_number < 41; ++frame_number) feedDemoFrame(writer, frame_number);
    require(writer.finish(), "Could not finish diagnostic recording: " + events.str());

    auto first = writer.directory() / "mode_1" / "t000000000000ms_0001";
    auto second = writer.directory() / "mode_2" / "t000000003125ms_0002";
    require(decodedFrames(first.string() + ".mp4") == 24 && decodedFrames(second.string() + ".mp4") == 16,
            "Diagnostic output has an unexpected number of video frames");
    const auto first_csv = readText(first.string() + ".csv");
    const auto second_csv = readText(second.string() + ".csv");
    require(first_csv.find("12,1375,1,NOT OBSERVED,,synthetic no light,4.500,0.850,1,11,written") != std::string::npos,
            "Missed observation should still be recorded");
    require(first_csv.find("21,2500,1,OBSERVED,0.82,,4.500,0.850,0,,skipped") != std::string::npos,
            "A dropped video frame must be logged but not assigned an index");
    require(first_csv.find("22,2625,1,OBSERVED,0.82,,4.500,0.850,1,20,written") != std::string::npos,
            "A skipped frame should not increase the video frame index");
    require(second_csv.find("26,3125,2,OBSERVED,0.82,,4.500,0.850,1,0,written") != std::string::npos,
            "Capture time must not reset on mode change; only the video frame index resets");
    std::cout << "PASS: annotated MP4, paired CSV, missed observation vs. recording skip, shared time origin\n";
    std::cout << "MODE_1_STEM=" << first.generic_string() << '\n';
    std::cout << "MODE_2_STEM=" << second.generic_string() << '\n';
}

// 模拟成品发布失败：保留诊断，但只能把试写的帧记为失败。
void testFinalizeFailure(const fs::path &root, const fs::path &schema) {
    std::ostringstream events;
    RecordingWriter writer(root, wall_start, tick_start, schema, 8, events);
    require(writer.setMode(1), "Could not start failure simulation");
    feedDemoFrame(writer, 0);
    const auto stem = writer.directory() / "mode_1" / "t000000000000ms_0001";
    fs::create_directory(stem.string() + ".mp4");
    require(!writer.finish(), "Existing final path should block publication");
    require(fs::is_directory(stem.string() + ".mp4") && !fs::exists(stem.string() + ".part.mp4"),
            "Failed finalize did not preserve the blocker directory or clean the draft");
    const auto csv = readText(stem.string() + ".csv");
    require(csv.find("1,0,1,OBSERVED,0.82,,4.500,0.850,0,,failed") != std::string::npos,
            "An unpublished video must not report a saved frame");
    std::cout << "PASS: failed video publication still logs an accurate failure\n";
}

// 模拟日志单独失败，已经通过回读检查的录像不能因此丢失。
void testCsvFailure(const fs::path &root, const fs::path &schema) {
    std::ostringstream events;
    RecordingWriter writer(root, wall_start, tick_start, schema, 8, events);
    require(writer.setMode(1), "Could not start CSV failure simulation");
    feedDemoFrame(writer, 0);
    const auto stem = writer.directory() / "mode_1" / "t000000000000ms_0001";
    fs::create_directory(stem.string() + ".csv");
    require(writer.finish() && decodedFrames(stem.string() + ".mp4") == 1, "CSV failure affected the MP4");
    require(events.str().find("CSV 未保存") != std::string::npos, "A CSV failure must be reported");
    std::cout << "PASS: missing CSV reported without losing valid video\n";
}

// 模拟长时间只有跳帧：不打开视频，也不允许待落盘日志无限增长。
void testLogLimit(const fs::path &root, const fs::path &schema) {
    std::ostringstream events;
    RecordingWriter writer(root, wall_start, tick_start, schema, 8, events);
    require(writer.setMode(1), "Could not start log limit simulation");
    FrameDiagnostics measurement;
    constexpr int offered = 9000;
    std::size_t kept = 0;
    for (int frame_number = 0; frame_number < offered; ++frame_number) {
        measurement.frame_id = static_cast<std::uint64_t>(frame_number);
        if (writer.noteSkippedFrame(tick_start + 1ms * frame_number, measurement)) ++kept;
    }
    require(writer.finish() && kept > 0 && kept < offered, "Pending diagnostics must stay bounded");
    const auto stem = writer.directory() / "mode_1" / "t000000000000ms_0001";
    require(!fs::exists(stem.string() + ".mp4"), "Skipped-only segment must not create video");
    const auto csv = readText(stem.string() + ".csv");
    require(static_cast<std::size_t>(std::count(csv.begin(), csv.end(), '\n')) == kept + 1,
            "CSV must contain the retained rows and header");
    require(events.str().find("诊断日志不完整") != std::string::npos, "Log limit must report omitted rows");
    std::cout << "PASS: skipped-only segment, bounded diagnostic buffer and overflow warning\n";
}

}

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "usage: recording_diagnostics_regression <output-root> <RawImage.bfbs>\n";
        return 2;
    }
    try {
        const fs::path root = argv[1];
        const fs::path schema = argv[2];
        testOverlay();
        testCsvFields();
        testVideoAndCsv(root / "demo", schema);
        testFinalizeFailure(root / "video-failure", schema);
        testCsvFailure(root / "csv-failure", schema);
        testLogLimit(root / "log-limit", schema);
    } catch (const std::exception &error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
