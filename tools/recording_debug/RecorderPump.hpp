// 调试录像入口的后台队列：接收独立视频源的帧，由唯一的后台线程调用
// RecordingWriter。它不读相机设备、串口或控制数据。
#ifndef RECORDING_DEBUG_RECORDER_PUMP_HPP_
#define RECORDING_DEBUG_RECORDER_PUMP_HPP_

#include "RecordingDiagnostics.hpp"
#include "RecordingSession.hpp"

#include <opencv2/core/mat.hpp>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <iosfwd>
#include <mutex>
#include <thread>

namespace dart::recording::debug {

enum class PumpState { Open, Stopping, Stopped, Failed };

struct PumpReport {
    std::size_t queued_frames = 0;  // 处于录像模式且入队的图像帧数。
    std::size_t skipped_frames = 0; // 队列过载而未入队的图像帧数。
    std::size_t omitted_logs = 0;   // 无法保留/写出的跳帧诊断行数。
    std::size_t write_failures = 0;
};

class RecorderPump {
public:
    // 只有显式收到 --record 的独立入口才创建此对象和线程。
    RecorderPump(std::filesystem::path output_root, std::filesystem::path raw_image_schema,
                 std::chrono::system_clock::time_point started_at, RecordingSession::Clock::time_point started_tick,
                 double fps, std::ostream &messages);
    ~RecorderPump();

    // 请求模式变化；没有可写帧时也能在后台收尾旧模式，不写设备。
    void setMode(int mode);
    // 仅共享图像引用，不深拷贝。提交后数据必须保持不可变。
    // 返回 false 表示未接收该帧图像；过载时尽可能保留其诊断信息。
    bool offer(const cv::Mat &frame, RecordingSession::Clock::time_point captured_at, FrameDiagnostics measurements);
    // 单向停止。只关入口并唤醒线程，不等待编码或文件收尾。
    void requestStop();
    PumpState state() const noexcept;
    // 程序或测试退出时调用，等待已有任务和文件收尾完成后再取统计。
    PumpReport wait();

private:
    struct Event {
        cv::Mat frame; // 为空时仅记录因队列压力跳过的帧。
        RecordingSession::Clock::time_point captured_at{};
        FrameDiagnostics measurements;
        int mode = 0;
        std::uint64_t revision = 0;
    };

    void run();

    const std::filesystem::path output_root_;
    const std::filesystem::path raw_image_schema_;
    const std::chrono::system_clock::time_point started_at_;
    const RecordingSession::Clock::time_point started_tick_;
    const double fps_;
    std::ostream &messages_;

    // 仅保护队列和控制状态；锁内不调用 RecordingWriter，也不进行日志 I/O。
    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<Event> pending_;
    std::size_t queued_images_ = 0; // 队列中的图像数量，不含后台正在处理的一帧。
    int requested_mode_ = 0;
    std::uint64_t mode_revision_ = 0; // 能区分即使没有帧的 1→0→1 两段录制。
    bool stop_requested_ = false;
    PumpReport report_; // 等线程结束后由调用方读取；计数更新通过 mutex_ 同步。
    std::atomic<PumpState> state_{PumpState::Open};
    std::thread worker_;
};

}

#endif
