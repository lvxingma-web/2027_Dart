// Phase 2 只用合成彩条帧测试 RecordingWriter，不需要相机或串口。
// 命令行传入输出根目录与 RawImage.bfbs；保留成品供人工验收。
#include "RecordingWriter.hpp"

#include "RawImage_generated.h"
#define MCAP_IMPLEMENTATION
#include "mcap/reader.hpp"
#include "mcap/writer.hpp"

#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using dart::recording::FrameWriteResult;
using dart::recording::RecordingSession;
using dart::recording::RecordingWriter;

const auto wall_start = std::chrono::system_clock::time_point{};
const auto tick_start = RecordingSession::Clock::time_point{} + 1s;

void require(bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}

cv::Mat demoFrame(int frame_number) {
    cv::Mat frame(96, 160, CV_8UC3, cv::Scalar(24, 24, 24));
    frame(cv::Rect(8, 16, 144, 8)).setTo(cv::Scalar(60, 120, 220));
    frame(cv::Rect(8 + frame_number * 8, 32, 24, 48)).setTo(cv::Scalar(220, 180, 30));
    return frame;
}

void checkMp4(const fs::path &path, int expected_frames) {
    cv::VideoCapture video(path.string());
    require(video.isOpened(), "OpenCV could not reopen MP4: " + path.string());
    cv::Mat frame;
    int decoded_frames = 0;
    while (video.read(frame)) {
        require(frame.size() == cv::Size(160, 96), "MP4 dimensions changed during encoding");
        ++decoded_frames;
    }
    require(decoded_frames == expected_frames, "Decoded MP4 frame count differs from successful writes");
    require(!fs::exists(path.parent_path() / (path.stem().string() + ".part.mp4")),
            "Temporary MP4 must not remain after successful finalize");
}

// 在模式 1 写满一卷；跳过一张坏帧，切模式后再显式收尾一卷。
void testMp4(const fs::path &root, const fs::path &schema) {
    std::ostringstream diagnostics;
    RecordingWriter writer(root, wall_start, tick_start, schema, 8, diagnostics, 16);
    const auto first = writer.directory() / "mode_1" / "t000000000000ms_0001.mp4";
    require(writer.writeFrame(demoFrame(0), tick_start) == FrameWriteResult::Skipped,
            "Mode 0 must not write a file");
    require(writer.setMode(1), "Could not enter mode 1");
    for (int frame_number = 0; frame_number < 16; ++frame_number) {
        if (frame_number == 1) {
            require(!fs::exists(first), "MP4 was published before finalize");
            require(writer.writeFrame(cv::Mat{}, tick_start + 100ms) == FrameWriteResult::Failed,
                    "An empty frame must not count as written");
        }
        require(writer.writeFrame(demoFrame(frame_number), tick_start + 125ms * frame_number)
                        == FrameWriteResult::Accepted, diagnostics.str());
    }
    checkMp4(first, 16);

    require(writer.writeFrame(demoFrame(0), tick_start + 2s) == FrameWriteResult::Accepted, diagnostics.str());
    require(writer.setMode(2), diagnostics.str());
    checkMp4(writer.directory() / "mode_1" / "t000000002000ms_0002.mp4", 1);
    require(writer.writeFrame(demoFrame(0), tick_start + 3s) == FrameWriteResult::Accepted, diagnostics.str());
    require(writer.finish(), diagnostics.str());
    checkMp4(writer.directory() / "mode_2" / "t000000003000ms_0003.mp4", 1);
    require(fs::is_empty(writer.directory() / "mode_1") == false, "No recordings published");
    std::cout << "PASS: MP4 complete, 16 frames decoded, split and mode switch verified\n";
    std::cout << "SAMPLE_MP4=" << first.generic_string() << '\n';
}

// 奇数尺寸刻意触发 MP4 不可用；用非连续 ROI 检查 MCAP 像素与行宽。
void testMcapFallback(const fs::path &root, const fs::path &schema) {
    std::ostringstream diagnostics;
    RecordingWriter writer(root, wall_start, tick_start, schema, 8, diagnostics);
    const cv::Mat source(8, 10, CV_8UC3, cv::Scalar(12, 34, 56));
    const cv::Mat roi = source(cv::Rect(1, 1, 7, 5));
    require(!roi.isContinuous(), "Fallback test must use non-contiguous image data");
    require(writer.setMode(2), "Could not enter mode 2");
    require(writer.writeFrame(roi, tick_start + 100ms) == FrameWriteResult::Accepted, diagnostics.str());
    require(writer.writeFrame(roi, tick_start + 150ms) == FrameWriteResult::Accepted, diagnostics.str());
    require(writer.setMode(0), diagnostics.str());
    const auto saved = writer.directory() / "mode_2" / "t000000000100ms_0001.mcap";
    require(!fs::exists(saved.parent_path() / "t000000000100ms_0001.mp4"), "Fallback must not publish an MP4");
    require(diagnostics.str().find("不能用普通播放器查看") != std::string::npos,
            "Fallback must explain that a regular player cannot open MCAP");

    mcap::McapReader reader;
    const auto status = reader.open(saved.string());
    require(status.ok(), "Could not reopen MCAP: " + status.message);
    int decoded_frames = 0;
    for (const auto &entry : reader.readMessages([](const mcap::Status &error) {
        throw std::runtime_error("MCAP read failed: " + error.message);
    })) {
        require(entry.schema && entry.schema->name == "foxglove.RawImage", "Wrong schema in fallback");
        require(entry.channel && entry.channel->topic == "/camera/image", "Wrong fallback image channel");
        flatbuffers::Verifier verifier(reinterpret_cast<const std::uint8_t *>(entry.message.data),
                                       entry.message.dataSize);
        require(verifier.VerifyBuffer<foxglove::RawImage>(), "Invalid image in MCAP");
        const auto *image = flatbuffers::GetRoot<foxglove::RawImage>(entry.message.data);
        require(image->width() == 7 && image->height() == 5 && image->step() == 21,
                "Fallback must preserve the odd-sized ROI without padding");
        require(image->encoding()->str() == "bgr8" && image->data()->size() == 105,
                "Fallback must store packed BGR pixels");
        require(image->data()->Get(102) == 12 && image->data()->Get(103) == 34
                        && image->data()->Get(104) == 56, "Wrong pixels in last row of fallback frame");
        const auto expected_ns = std::uint64_t(100 + decoded_frames * 50) * 1000000;
        require(entry.message.logTime == expected_ns && image->timestamp()->nsec() == expected_ns,
                "MCAP image time must reflect the captured frame time");
        ++decoded_frames;
    }
    require(decoded_frames == 2, "Expected two readable MCAP images");
    std::cout << "PASS: MCAP fallback warning, two images and metadata decoded\n";
    std::cout << "SAMPLE_MCAP=" << saved.generic_string() << '\n';
}

// 让两种输出都打不开，检查失败不会留下成品或报告保存成功。
void testBothUnavailable(const fs::path &root) {
    std::ostringstream diagnostics;
    RecordingWriter writer(root, wall_start, tick_start, root / "missing-schema.bfbs", 8, diagnostics);
    const cv::Mat odd_frame(5, 7, CV_8UC3, cv::Scalar(12, 34, 56));
    require(writer.setMode(1), "Could not enter mode 1");
    require(writer.writeFrame(odd_frame, tick_start) == FrameWriteResult::Failed, "Both formats must fail here");
    require(writer.finish(), "There should be no pending output to finish");
    require(fs::is_empty(writer.directory() / "mode_1"), "Failed recording must not leave a file");
    const auto report = diagnostics.str();
    require(report.find("录像失败") != std::string::npos && report.find("录像已保存") == std::string::npos,
            "A failed recording must not be reported as saved");
    std::cout << "PASS: both formats unavailable, no success or output reported\n";
}

}

int main(int argc, char **argv) {
    if (argc != 3) {
        std::cerr << "usage: recording_writer_regression <output-root> <RawImage.bfbs>\n";
        return 2;
    }
    try {
        const fs::path root = argv[1];
        const fs::path schema = argv[2];
        testMp4(root / "mp4", schema);
        testMcapFallback(root / "fallback", schema);
        testBothUnavailable(root / "error");
    } catch (const std::exception &error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
