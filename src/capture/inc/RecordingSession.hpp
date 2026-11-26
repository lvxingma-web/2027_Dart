// Phase 1 录像会话接口：负责目录、命名和分卷，不负责写视频或日志。
// RecordingSession.cpp 实现本接口，tests/recording_session_regression.cpp
// 用模拟模式和时间验证行为。目前未接入旧 Capture 模块或主程序。
#ifndef RECORDING_SESSION_HPP_
#define RECORDING_SESSION_HPP_

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>

namespace dart::recording {

struct RecordingSegment {
    // 本次运行内的分段序号，跨模式递增，用于识别写入结果属于哪一段。
    std::size_t index;
    // 包含运行目录和模式目录的不带后缀路径。写入方可追加 .mp4、.mcap 或 .csv。
    std::filesystem::path stem;
};

// 一个对象对应一次程序运行，由同一个录像消费者持有，不在采集线程创建目录。
// 写入方先传递模式，再为每帧取分段路径，最后仅对写成功的帧确认写入。
class RecordingSession {
public:
    // 单调时钟；启动和采集时刻都必须取自该时钟。
    using Clock = std::chrono::steady_clock;

    // output_root：所有运行目录的父目录，例如 bag/。
    // started_at：程序启动的系统时间，只用于生成 UTC 运行目录名。
    // started_tick：程序启动的单调时钟时刻，是所有相对时间的零点。
    // frames_per_segment：每卷成功写入的帧数上限，必须大于 0。
    // 当前默认 2000；接入写入方时可传入 capture.json 的 frame_cnt。
    RecordingSession(const std::filesystem::path &output_root,
                     std::chrono::system_clock::time_point started_at,
                     Clock::time_point started_tick,
                     std::size_t frames_per_segment = 2000);
    RecordingSession(const RecordingSession &) = delete;
    RecordingSession &operator=(const RecordingSession &) = delete;

    // 返回本次运行独占的目录，其下有 mode_1 和 mode_2。
    const std::filesystem::path &directory() const noexcept;
    // 返回录像使用的模式值：1/2 录像，0 不录像（含未知输入）。
    int mode() const noexcept;
    // 返回采集时刻距程序启动的毫秒数；早于启动的时刻视为无效输入。
    std::chrono::milliseconds elapsed(Clock::time_point captured_at) const;

    // mode=1/2 允许录像；其余值按不录像处理。即使没有帧也要传递模式变化。
    // 返回 true 表示录像模式发生切换，写入方应关闭旧文件（若已打开）。
    // 重复传入同一模式时保留原段，不会因每帧携带 mode 而频繁切文件。
    bool setMode(int mode) noexcept;

    // 按采集顺序传入 captured_at。非录像模式返回空；录像时复用当前段，
    // 或用新段首帧的相对时间生成路径。本函数只选路径，不创建视频文件。
    std::optional<RecordingSegment> segmentForFrame(Clock::time_point captured_at);

    // segment_index 取自写入该帧所用的分段。失败或跳过的帧不要调用；
    // 已过期的分段编号会被拒绝。返回 true 表示已满，写入方应收尾，
    // 下一帧调用 segmentForFrame 时会取得新卷路径。
    bool markFrameWritten(std::size_t segment_index);

    // 写入方主动收尾或丢弃当前段时调用；保留当前模式和启动时钟。
    void endSegment() noexcept;

private:
    // 相对时间零点和每卷帧数上限在一次运行中固定不变。
    const Clock::time_point started_tick_;
    const std::size_t frames_per_segment_;
    // 本次启动的独占目录，包含两个模式子目录。
    std::filesystem::path directory_;
    // 当前录像模式；0 代表不录像。
    int mode_ = 0;
    // 下一个分段编号：切模式和分卷都不归零。
    std::size_t next_segment_index_ = 1;
    // 当前段成功写入的帧数；切模式或卷满时清零。
    std::size_t frames_written_ = 0;
    // 当前分段路径；尚未收到该段的首帧，或刚结束旧段时为空。
    std::optional<RecordingSegment> segment_;
};

}

#endif
