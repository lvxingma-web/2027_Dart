// Phase 4 后台队列测试：只用不可变的合成帧，不创建窗口或连接控制模块。
#include "RecorderPump.hpp"

#define MCAP_IMPLEMENTATION
#include "mcap/writer.hpp"

#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using dart::recording::FrameDiagnostics;
using dart::recording::RecordingSession;
using dart::recording::debug::PumpState;
using dart::recording::debug::RecorderPump;
const auto wall_start = std::chrono::system_clock::time_point{};

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

int countFrames(const fs::path &path) {
    cv::VideoCapture video(path.string());
    require(video.isOpened(), "Could not reopen mode test MP4");
    cv::Mat frame;
    int count = 0;
    while (video.read(frame)) ++count;
    return count;
}

void testModeAndStop(const fs::path &root, const fs::path &schema) {
    std::ostringstream messages;
    const auto start = RecordingSession::Clock::now();
    RecorderPump pump(root, schema, wall_start, start, 30, messages);
    const cv::Mat frame(96, 160, CV_8UC3, cv::Scalar(20, 60, 180));
    FrameDiagnostics measurements;
    require(!pump.offer(frame, start, measurements), "Mode 0 must not enqueue frames");
    pump.setMode(1);
    measurements.frame_id = 1;
    require(pump.offer(frame, start + 10ms, measurements), "Mode 1 must enqueue frames");
    // 不给中间的 mode 0 提交任何帧；回到 mode 1 仍应开新段。
    pump.setMode(0);
    pump.setMode(1);
    measurements.frame_id = 2;
    require(pump.offer(frame, start + 20ms, measurements), "Mode 1 should reopen before stop");

    pump.requestStop();
    pump.requestStop();
    pump.setMode(0);
    pump.setMode(2);
    require(!pump.offer(frame, start + 30ms, measurements), "Mode changes must not re-enable recording after stop");
    const auto report = pump.wait();
    require(report.queued_frames == 2 && report.skipped_frames == 0 && report.write_failures == 0
                    && pump.state() == PumpState::Stopped, "Stop did not finish the pending frames");
    const auto run = root / "run_19700101T000000Z_0001";
    const auto first = run / "mode_1" / "t000000000010ms_0001";
    const auto second = run / "mode_1" / "t000000000020ms_0002";
    require(countFrames(first.string() + ".mp4") == 1 && countFrames(second.string() + ".mp4") == 1,
            "Returning to the same mode must produce two separate files");
    require(fs::is_regular_file(first.string() + ".csv") && fs::is_regular_file(second.string() + ".csv")
                    && fs::is_empty(run / "mode_2"), "Stop must preserve CSV and not create later-mode recordings");
    std::cout << "PASS: frameless mode switch, asynchronous stop, idempotent F8 action\n";
}

void testOverload(const fs::path &root, const fs::path &schema) {
    std::ostringstream messages;
    const auto start = RecordingSession::Clock::now();
    RecorderPump pump(root, schema, wall_start, start, 60, messages);
    pump.setMode(2);
    const cv::Mat frame(384, 640, CV_8UC3, cv::Scalar(20, 60, 180));
    constexpr std::uint64_t burst_frames = 5000;
    FrameDiagnostics measurements;
    // 故意不等待编码，快速提交同一不可变缓冲区，模型化写入端持续跟不上。
    for (std::uint64_t frame_number = 0; frame_number < burst_frames; ++frame_number) {
        measurements.frame_id = frame_number;
        pump.offer(frame, RecordingSession::Clock::now(), measurements);
    }
    const auto report = pump.wait();
    require(report.queued_frames > 0 && report.skipped_frames > 0 && report.write_failures == 0,
            "Overload must skip some image frames without failing the writer");
    require(report.queued_frames + report.skipped_frames == burst_frames && report.omitted_logs <= report.skipped_frames,
            "Overload counters must account for all offered frames");
    if (report.omitted_logs > 0) {
        require(messages.str().find("诊断日志不完整") != std::string::npos,
                "Queue overflow must not silently omit diagnostic records");
    }
    std::cout << "PASS: bounded queue under overload; skipped=" << report.skipped_frames
              << " omitted_logs=" << report.omitted_logs << '\n';
}

}

int main(int argc, char **argv) {
    if (argc != 3) return 2;
    try {
        const fs::path root = argv[1];
        testModeAndStop(root / "stop", argv[2]);
        testOverload(root / "overload", argv[2]);
    } catch (const std::exception &error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
