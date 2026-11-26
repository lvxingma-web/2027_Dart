// 实现 RecordingWriter.hpp。RecordingSession 只提供分段路径；
// 此文件负责编码、MCAP 后备、收尾检查和成品发布。
#include "RecordingWriter.hpp"

#include "RecordingDiagnostics.hpp"
#include "RawImage_generated.h"
#include "mcap/writer.hpp"

#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>

#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace dart::recording {
namespace {

// 控制待落盘的诊断记录数量；异常长的跳帧区间不能无限堆积内存。
constexpr std::size_t max_diagnostic_rows = 8192;

double checkedFps(double fps) {
    if (!std::isfinite(fps) || fps <= 0) {
        throw std::invalid_argument("MP4 frame rate must be finite and positive");
    }
    return fps;
}

}

struct RecordingWriter::Output {
    explicit Output(cv::Size frame_size) : size(frame_size) {}

    ~Output() {
        // 放弃失败的段时不要让 MCAP 析构再次尝试写文件尾。
        mcap_writer.terminate();
        try { video.release(); } catch (...) {}
        if (stream.is_open()) {
            stream.exceptions(std::ios::goodbit);
            stream.close();
        }
        if (owns_draft) {
            std::error_code error;
            std::filesystem::remove(draft_path, error);
        }
    }

    void selectPaths(const std::filesystem::path &stem, const char *suffix) {
        final_path = stem;
        final_path += suffix;
        draft_path = stem;
        draft_path += ".part";
        draft_path += suffix;
        if (std::filesystem::exists(final_path) || std::filesystem::exists(draft_path)) {
            throw std::runtime_error("Recording output path already exists: " + final_path.string());
        }
        owns_draft = true;
    }

    void openMp4(const std::filesystem::path &stem, double fps) {
        // 部分后端会静默裁掉奇数宽高的最后一行或列，不接受这种输出。
        if (size.width % 2 != 0 || size.height % 2 != 0) {
            throw std::runtime_error("MP4 recording requires even frame dimensions");
        }
        selectPaths(stem, ".mp4");
        const int codec = cv::VideoWriter::fourcc('m', 'p', '4', 'v');
        if (!video.open(draft_path.string(), codec, fps, size, true)) {
            throw std::runtime_error("OpenCV could not open an MP4 encoder");
        }
    }

    void openMcap(const std::filesystem::path &stem, const std::filesystem::path &schema_path) {
        std::ifstream schema_file(schema_path, std::ios::binary);
        if (!schema_file) throw std::runtime_error("Cannot read RawImage schema: " + schema_path.string());
        const std::string schema_data((std::istreambuf_iterator<char>(schema_file)),
                                      std::istreambuf_iterator<char>());
        if (schema_data.empty() || schema_file.bad()) throw std::runtime_error("Invalid RawImage schema file");

        selectPaths(stem, ".mcap");
        // 让写入和 flush 的失败成为异常；不能仅凭 MCAP 的状态码判断磁盘写入成功。
        stream.exceptions(std::ios::failbit | std::ios::badbit);
        stream.open(draft_path, std::ios::binary | std::ios::out);
        mcap::McapWriterOptions options("");
        options.compression = mcap::Compression::None;
        mcap_writer.open(stream, options);
        mcap::Schema schema("foxglove.RawImage", "flatbuffer", schema_data);
        mcap_writer.addSchema(schema);
        mcap::Channel channel("/camera/image", "flatbuffer", schema.id);
        mcap_writer.addChannel(channel);
        channel_id = channel.id;
        is_mcap = true;
    }

    void write(const cv::Mat &frame, std::chrono::system_clock::time_point captured_at) {
        if (is_mcap) {
            // ROI 可能带有行间隔。压紧后按 bgr8 和实际行宽记录，不写入间隔字节。
            const cv::Mat packed = frame.isContinuous() ? frame : frame.clone();
            const auto timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    captured_at.time_since_epoch()).count();
            constexpr std::int64_t ns_per_second = 1000000000;
            const foxglove::Time image_time(static_cast<std::uint32_t>(timestamp / ns_per_second),
                                           static_cast<std::uint32_t>(timestamp % ns_per_second));
            builder.Clear();
            const auto frame_id = builder.CreateString("camera");
            const auto encoding = builder.CreateString("bgr8");
            const auto pixels = builder.CreateVector(packed.ptr<std::uint8_t>(), packed.total() * packed.elemSize());
            builder.Finish(foxglove::CreateRawImage(builder, &image_time, frame_id, size.width, size.height,
                                                    encoding, static_cast<std::uint32_t>(packed.step[0]), pixels));
            mcap::Message message{};
            message.channelId = channel_id;
            message.sequence = static_cast<std::uint32_t>(accepted_frames + 1);
            message.logTime = static_cast<mcap::Timestamp>(timestamp);
            message.publishTime = message.logTime;
            message.data = reinterpret_cast<const std::byte *>(builder.GetBufferPointer());
            message.dataSize = builder.GetSize();
            const auto status = mcap_writer.write(message);
            if (!status.ok()) throw std::runtime_error(status.message);
        } else {
            video.write(frame);
        }
        ++accepted_frames;
    }

    void finalize() {
        if (is_mcap) {
            mcap_writer.close();
            stream.close();
        } else {
            video.release();
            // VideoWriter::write/release 不返回写入状态。收尾后至少检查首帧、
            // 尺寸和容器帧数，避免把未写完的容器当作成品。
            cv::VideoCapture check(draft_path.string());
            cv::Mat sample;
            if (!check.isOpened() || check.get(cv::CAP_PROP_FRAME_COUNT) != static_cast<double>(accepted_frames)
                    || !check.read(sample) || sample.size() != size) {
                throw std::runtime_error("Finished MP4 could not be read with the expected size and frame count");
            }
        }
        if (std::filesystem::exists(final_path)) {
            throw std::runtime_error("Refusing to replace an existing recording: " + final_path.string());
        }
        std::filesystem::rename(draft_path, final_path);
        owns_draft = false;
    }

    const cv::Size size; // 每段固定尺寸，尺寸变化不能悄悄写坏视频。
    std::filesystem::path draft_path;
    std::filesystem::path final_path;
    bool owns_draft = false;
    bool is_mcap = false;
    std::size_t accepted_frames = 0;
    cv::VideoWriter video;
    std::ofstream stream;
    mcap::McapWriter mcap_writer;
    mcap::ChannelId channel_id = 0;
    flatbuffers::FlatBufferBuilder builder;
};

struct RecordingWriter::FrameLog {
    explicit FrameLog(const std::filesystem::path &segment_stem) : stem(segment_stem) {}

    void save(bool recording_published) const {
        auto final_path = stem;
        final_path += ".csv";
        auto draft_path = stem;
        draft_path += ".part.csv";
        if (std::filesystem::exists(final_path) || std::filesystem::exists(draft_path)) {
            throw std::runtime_error("Diagnostic CSV path already exists: " + final_path.string());
        }
        try {
            std::ofstream file;
            file.exceptions(std::ios::failbit | std::ios::badbit);
            file.open(draft_path, std::ios::binary);
            writeDiagnosticHeader(file);
            for (const auto &row : rows) writeDiagnosticRow(file, row, recording_published);
            file.close();
            std::filesystem::rename(draft_path, final_path);
        } catch (...) {
            std::error_code cleanup_error;
            std::filesystem::remove(draft_path, cleanup_error);
            throw;
        }
    }

    // 与录像共用不带扩展名的路径；即使录像失败，CSV 仍可保存现场记录。
    const std::filesystem::path stem;
    std::vector<DiagnosticRow> rows;
    std::size_t omitted_rows = 0; // 超出暂存上限、来不及记入的诊断行数。
};

RecordingWriter::RecordingWriter(const std::filesystem::path &output_root,
                                 std::chrono::system_clock::time_point started_at,
                                 RecordingSession::Clock::time_point started_tick,
                                 const std::filesystem::path &raw_image_schema, double fps,
                                 std::ostream &diagnostics, std::size_t frames_per_segment)
    : fps_(checkedFps(fps)), session_(output_root, started_at, started_tick, frames_per_segment),
      started_at_(started_at), raw_image_schema_(raw_image_schema), diagnostics_(diagnostics) {}

RecordingWriter::~RecordingWriter() {
    // 正常退出时调用方应主动调用 finish() 检查结果，析构只是最后一道收尾。
    try { finish(); } catch (...) {}
}

const std::filesystem::path &RecordingWriter::directory() const noexcept {
    return session_.directory();
}

bool RecordingWriter::setMode(int mode) {
    return !session_.setMode(mode) || finish();
}

bool RecordingWriter::openOutput(const RecordingSegment &segment, const cv::Mat &frame) {
    try {
        auto candidate = std::make_unique<Output>(frame.size());
        candidate->openMp4(segment.stem, fps_);
        output_ = std::move(candidate);
        return true;
    } catch (const std::exception &error) {
        diagnostics_ << "MP4 不可用: " << error.what() << '\n';
    }
    try {
        auto candidate = std::make_unique<Output>(frame.size());
        candidate->openMcap(segment.stem, raw_image_schema_);
        output_ = std::move(candidate);
        diagnostics_ << "已切换到 MCAP 后备录像，不能用普通播放器查看。\n";
        return true;
    } catch (const std::exception &error) {
        diagnostics_ << "录像失败，MCAP 也不可用: " << error.what() << '\n';
        return false;
    }
}

DiagnosticRow *RecordingWriter::appendDiagnostics(const RecordingSegment &segment, std::chrono::milliseconds elapsed,
                                                  const FrameDiagnostics &measurements) {
    try {
        if (!frame_log_) frame_log_ = std::make_unique<FrameLog>(segment.stem);
        if (frame_log_->rows.size() >= max_diagnostic_rows) {
            ++frame_log_->omitted_rows;
            if (frame_log_->omitted_rows == 1) diagnostics_ << "诊断日志不完整：当前段超过暂存上限。\n";
            return nullptr;
        }
        frame_log_->rows.push_back({measurements, elapsed, session_.mode(), FrameDisposition::Failed, std::nullopt});
        return &frame_log_->rows.back();
    } catch (const std::exception &error) {
        diagnostics_ << "诊断日志不完整，无法暂存当前帧: " << error.what() << '\n';
        return nullptr;
    }
}

void RecordingWriter::publishDiagnostics(bool recording_published) {
    auto log = std::move(frame_log_);
    if (!log) return;
    if (log->omitted_rows) diagnostics_ << "诊断日志不完整，缺少 " << log->omitted_rows << " 行。\n";
    try {
        log->save(recording_published);
    } catch (const std::exception &error) {
        // 日志故障不丢弃已经通过校验的录像成品。
        diagnostics_ << "诊断日志不完整，CSV 未保存: " << error.what() << '\n';
    }
}

bool RecordingWriter::noteSkippedFrame(RecordingSession::Clock::time_point captured_at,
                                       const FrameDiagnostics &measurements) {
    try {
        const auto segment = session_.segmentForFrame(captured_at);
        if (!segment) return false;
        auto *row = appendDiagnostics(*segment, session_.elapsed(captured_at), measurements);
        if (!row) return false;
        row->disposition = FrameDisposition::Skipped;
        return true;
    } catch (const std::exception &error) {
        diagnostics_ << "诊断日志不完整，无法记录跳帧: " << error.what() << '\n';
        return false;
    }
}

FrameWriteResult RecordingWriter::writeFrame(const cv::Mat &frame, RecordingSession::Clock::time_point captured_at,
                                            const FrameDiagnostics *measurements) {
    try {
        const auto segment = session_.segmentForFrame(captured_at);
        if (!segment) return FrameWriteResult::Skipped;
        const auto elapsed = session_.elapsed(captured_at);
        auto *row = measurements ? appendDiagnostics(*segment, elapsed, *measurements) : nullptr;
        if (frame.empty() || frame.dims != 2 || frame.type() != CV_8UC3
                || (output_ && frame.size() != output_->size)) {
            // 错误输入不增加已写帧数，也不影响同一段已经接受的好帧。
            diagnostics_ << "录像帧被拒绝：需要非空、尺寸一致的 BGR8 图像。\n";
            return FrameWriteResult::Failed;
        }
        if (!output_ && !openOutput(*segment, frame)) {
            session_.endSegment();
            publishDiagnostics(false);
            return FrameWriteResult::Failed;
        }
        // 只叠加编码副本，不改动传入图像或任何上游处理使用的画面。
        const cv::Mat annotated = measurements
                ? drawRecordingDiagnostics(frame, *measurements, session_.mode(), elapsed) : frame;
        output_->write(annotated, started_at_ + elapsed);
        if (row) {
            row->disposition = FrameDisposition::Accepted;
            row->frame_index = output_->accepted_frames - 1;
        }
        if (session_.markFrameWritten(segment->index) && !finish()) return FrameWriteResult::Failed;
        return FrameWriteResult::Accepted;
    } catch (const std::exception &error) {
        // 异常可能发生在半次写入后，整段不发布，下一帧从新段开始。
        output_.reset();
        session_.endSegment();
        publishDiagnostics(false);
        diagnostics_ << "录像失败，当前段未保存: " << error.what() << '\n';
        return FrameWriteResult::Failed;
    }
}

bool RecordingWriter::finish() {
    session_.endSegment();
    auto output = std::move(output_);
    bool published = false;
    if (output) {
        try {
            output->finalize();
            published = true;
            diagnostics_ << "录像已保存: " << output->final_path.string() << '\n';
        } catch (const std::exception &error) {
            diagnostics_ << "录像收尾失败，当前段未发布: " << error.what() << '\n';
        }
    }
    publishDiagnostics(published);
    return !output || published;
}

}
