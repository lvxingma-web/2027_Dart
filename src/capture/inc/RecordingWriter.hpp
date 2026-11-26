// 录像写入接口：复用 RecordingSession 的分段路径，
// 将调用方提供的 BGR 图像写成 MP4；MP4 不能打开时尝试 MCAP。
// 提供 FrameDiagnostics 时，用 RecordingDiagnostics 叠加画面并生成同名 CSV。
// 不采集图像、不读写串口。
#ifndef RECORDING_WRITER_HPP_
#define RECORDING_WRITER_HPP_

#include "RecordingSession.hpp"

#include <iosfwd>
#include <memory>

namespace cv { class Mat; }

namespace dart::recording {

struct FrameDiagnostics;
struct DiagnosticRow;

enum class FrameWriteResult {
    Skipped,  // 当前模式不录像。
    Accepted, // 帧已交给写入器；成品是否有效以分卷收尾结果为准。
    Failed
};

// 设计为由单个录像消费者调用。编码、校验和磁盘操作均为同步操作，
// 不要从实时采集线程直接调用。
class RecordingWriter {
public:
    // started_at / started_tick 是程序启动时的两种时钟读数。
    // raw_image_schema 指向随项目提供的 RawImage.bfbs，只在 MCAP 后备时读取。
    // fps 是 MP4 的播放帧率；diagnostics 接收降级、失败和落盘结果。
    RecordingWriter(const std::filesystem::path &output_root,
                    std::chrono::system_clock::time_point started_at,
                    RecordingSession::Clock::time_point started_tick,
                    const std::filesystem::path &raw_image_schema,
                    double fps, std::ostream &diagnostics,
                    std::size_t frames_per_segment = 2000);
    ~RecordingWriter();

    const std::filesystem::path &directory() const noexcept;
    // 切模式会收尾旧段。返回上一段是否正常保存，无旧段时也返回 true。
    bool setMode(int mode);
    // frame 应为 CV_8UC3，可以是非连续的 ROI；captured_at 取自单调时钟。
    // 诊断录像应对每帧传入 measurements；没有检测数据可使用默认的 Unavailable。
    FrameWriteResult writeFrame(const cv::Mat &frame, RecordingSession::Clock::time_point captured_at,
                                const FrameDiagnostics *measurements = nullptr);
    // 录像模式中已经决定跳过的帧只写 CSV，不编码，也不计入分卷。
    bool noteSkippedFrame(RecordingSession::Clock::time_point captured_at, const FrameDiagnostics &measurements);
    // 显式收尾，不改变模式。返回录像是否保存，CSV 错误单独输出到 diagnostics。
    bool finish();

private:
    struct Output;
    struct FrameLog;
    bool openOutput(const RecordingSegment &segment, const cv::Mat &frame);
    DiagnosticRow *appendDiagnostics(const RecordingSegment &segment, std::chrono::milliseconds elapsed,
                                     const FrameDiagnostics &measurements);
    void publishDiagnostics(bool recording_published);

    const double fps_;
    RecordingSession session_;
    const std::chrono::system_clock::time_point started_at_;
    const std::filesystem::path raw_image_schema_;
    std::ostream &diagnostics_;
    // 当前段的编码器和临时文件。没有实际写入任务时不打开文件。
    std::unique_ptr<Output> output_;
    // 当前段的诊断记录，收尾时根据录像的最终结果填写是否成功。
    std::unique_ptr<FrameLog> frame_log_;
};

}

#endif
