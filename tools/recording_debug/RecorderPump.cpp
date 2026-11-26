// 实现 RecorderPump.hpp：把编码、分卷校验和 CSV 收尾留在后台线程。
#include "RecorderPump.hpp"

#include "RecordingWriter.hpp"

#include <exception>
#include <ostream>
#include <utility>

namespace dart::recording::debug {
namespace {

constexpr std::size_t max_pending_images = 4;
constexpr std::size_t max_pending_events = 256; // 图像 + 仅含元数据的跳帧事件。

}

RecorderPump::RecorderPump(std::filesystem::path output_root, std::filesystem::path raw_image_schema,
                           std::chrono::system_clock::time_point started_at,
                           RecordingSession::Clock::time_point started_tick, double fps, std::ostream &messages)
    : output_root_(std::move(output_root)), raw_image_schema_(std::move(raw_image_schema)),
      started_at_(started_at), started_tick_(started_tick), fps_(fps), messages_(messages) {
    worker_ = std::thread(&RecorderPump::run, this);
}

RecorderPump::~RecorderPump() {
    wait();
}

void RecorderPump::setMode(int mode) {
    const int normalized = mode == 1 || mode == 2 ? mode : 0;
    {
        std::lock_guard lock(mutex_);
        if (stop_requested_ || normalized == requested_mode_) return;
        requested_mode_ = normalized;
        ++mode_revision_;
    }
    ready_.notify_one();
}

bool RecorderPump::offer(const cv::Mat &frame, RecordingSession::Clock::time_point captured_at,
                         FrameDiagnostics measurements) {
    bool keep_image;
    {
        std::lock_guard lock(mutex_);
        if (stop_requested_ || requested_mode_ == 0 || frame.empty()) return false;
        if (pending_.size() == max_pending_events) {
            ++report_.skipped_frames;
            ++report_.omitted_logs;
            return false;
        }
        keep_image = queued_images_ < max_pending_images;
        pending_.push_back({keep_image ? frame : cv::Mat{}, captured_at, std::move(measurements),
                            requested_mode_, mode_revision_});
        if (keep_image) {
            ++queued_images_;
            ++report_.queued_frames;
        } else {
            ++report_.skipped_frames;
        }
    }
    ready_.notify_one();
    return keep_image;
}

void RecorderPump::requestStop() {
    {
        std::lock_guard lock(mutex_);
        if (stop_requested_) return;
        stop_requested_ = true;
        state_.store(PumpState::Stopping);
    }
    ready_.notify_one();
}

PumpState RecorderPump::state() const noexcept {
    return state_.load();
}

PumpReport RecorderPump::wait() {
    requestStop();
    if (worker_.joinable()) worker_.join();
    return report_;
}

void RecorderPump::run() {
    std::size_t failed = 0;
    std::size_t logs_failed = 0;
    try {
        RecordingWriter writer(output_root_, started_at_, started_tick_, raw_image_schema_, fps_, messages_);
        std::uint64_t applied_revision = 0;
        for (;;) {
            Event event;
            bool has_frame_event = false;
            {
                std::unique_lock lock(mutex_);
                ready_.wait(lock, [&] {
                    return stop_requested_ || !pending_.empty() || mode_revision_ != applied_revision;
                });
                if (!pending_.empty()) {
                    event = std::move(pending_.front());
                    pending_.pop_front();
                    has_frame_event = true;
                    if (!event.frame.empty()) --queued_images_;
                } else if (stop_requested_) {
                    break;
                } else {
                    event.mode = requested_mode_;
                    event.revision = mode_revision_;
                }
            }

            if (event.revision != applied_revision) {
                // 若中间模式没有任何帧，仍须关闭旧卷，不能续写到回到同模式的新段。
                if (!writer.finish()) ++failed;
                if (!writer.setMode(event.mode)) ++failed;
                applied_revision = event.revision;
            }
            if (!has_frame_event) continue;
            const auto now = RecordingSession::Clock::now();
            if (now >= event.captured_at) {
                event.measurements.frame_age = std::chrono::duration_cast<std::chrono::microseconds>(
                        now - event.captured_at);
            }
            if (event.frame.empty()) {
                if (!writer.noteSkippedFrame(event.captured_at, event.measurements)) ++logs_failed;
            } else if (writer.writeFrame(event.frame, event.captured_at, &event.measurements) != FrameWriteResult::Accepted) {
                ++failed;
            }
        }
        if (!writer.finish()) ++failed;
    } catch (const std::exception &error) {
        ++failed;
        messages_ << "调试录像失败: " << error.what() << '\n';
    }

    std::size_t omitted;
    {
        std::lock_guard lock(mutex_);
        stop_requested_ = true;
        // 异常退出时，从未处理过的事件也不能伪装为已写的帧或日志。
        report_.omitted_logs += logs_failed + pending_.size();
        report_.write_failures = failed;
        omitted = report_.omitted_logs;
        pending_.clear();
        queued_images_ = 0;
    }
    if (omitted) messages_ << "诊断日志不完整：缺少 " << omitted << " 条后台队列记录。\n";
    state_.store(failed ? PumpState::Failed : PumpState::Stopped);
}

}
