// 实现 RecordingSession.hpp：隔离文件命名规则和分卷状态，
// 让后续写入模块不必自行判断何时换目录或新建文件。
#include "RecordingSession.hpp"

#include <ctime>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>

namespace dart::recording {
namespace {

// 将启动时刻转为运行目录前缀，例如 run_20261122T010000Z_。
// Z 表示 UTC，与后续用于帧命名的相对时间不混用。
std::string runPrefix(std::chrono::system_clock::time_point started_at) {
    const std::time_t timestamp = std::chrono::system_clock::to_time_t(started_at);
    std::tm utc{};
#ifdef _WIN32
    if (gmtime_s(&utc, &timestamp) != 0) {
#else
    if (gmtime_r(&timestamp, &utc) == nullptr) {
#endif
        throw std::runtime_error("Invalid recording session start time");
    }

    std::ostringstream prefix;
    prefix.imbue(std::locale::classic());
    prefix << "run_" << std::put_time(&utc, "%Y%m%dT%H%M%SZ") << '_';
    return prefix.str();
}

// 在录像根目录下为本次运行创建独占目录。suffix 是同一秒内的防冲突序号。
std::filesystem::path createRunDirectory(const std::filesystem::path &output_root,
                                         const std::string &prefix) {
    std::filesystem::create_directories(output_root);
    // 直接尝试创建目录：同一秒启动的两个进程也不复用已有目录。
    for (std::size_t suffix = 1; ; ++suffix) {
        std::ostringstream name;
        name.imbue(std::locale::classic());
        name << prefix << std::setfill('0') << std::setw(4) << suffix;
        const auto candidate = output_root / name.str();
        if (std::filesystem::create_directory(candidate)) {
            return candidate;
        }
    }
}

}

RecordingSession::RecordingSession(const std::filesystem::path &output_root,
                                   std::chrono::system_clock::time_point started_at,
                                   Clock::time_point started_tick,
                                   std::size_t frames_per_segment)
    : started_tick_(started_tick), frames_per_segment_(frames_per_segment) {
    if (frames_per_segment_ == 0) {
        throw std::invalid_argument("Recording segment frame limit must be positive");
    }
    directory_ = createRunDirectory(output_root, runPrefix(started_at));
    std::filesystem::create_directory(directory_ / "mode_1");
    std::filesystem::create_directory(directory_ / "mode_2");
}

const std::filesystem::path &RecordingSession::directory() const noexcept {
    return directory_;
}

int RecordingSession::mode() const noexcept {
    return mode_;
}

std::chrono::milliseconds RecordingSession::elapsed(Clock::time_point captured_at) const {
    if (captured_at < started_tick_) {
        throw std::invalid_argument("Frame timestamp precedes recording session start");
    }
    // 相对时刻使用单调时钟，避免系统校时影响文件排序和画面时间。
    return std::chrono::duration_cast<std::chrono::milliseconds>(captured_at - started_tick_);
}

bool RecordingSession::setMode(int mode) noexcept {
    // 只识别录像模式 1 和 2；未知模式不应创建录像段。
    const int next_mode = (mode == 1 || mode == 2) ? mode : 0;
    if (mode_ == next_mode) {
        return false;
    }
    mode_ = next_mode;
    // 关闭文件由写入方负责；这里丢弃路径，让重新进入模式时从新段开始。
    endSegment();
    return true;
}

std::optional<RecordingSegment> RecordingSession::segmentForFrame(Clock::time_point captured_at) {
    if (mode_ == 0) {
        return std::nullopt;
    }

    if (!segment_) {
        // 新段以首帧时间命名，补零便于排序；同一毫秒开新段时由编号区分。
        std::ostringstream name;
        name.imbue(std::locale::classic());
        name << 't' << std::setfill('0') << std::setw(12) << elapsed(captured_at).count()
             << "ms_" << std::setw(4) << next_segment_index_;
        const char *mode_directory = (mode_ == 1) ? "mode_1" : "mode_2";
        segment_ = RecordingSegment{next_segment_index_, directory_ / mode_directory / name.str()};
        ++next_segment_index_;
    }
    return segment_;
}

bool RecordingSession::markFrameWritten(std::size_t segment_index) {
    // 模式切换或分卷后，旧文件的完成通知不能记到新卷。
    if (!segment_ || segment_->index != segment_index) {
        throw std::logic_error("Write does not belong to the active recording segment");
    }
    ++frames_written_;
    if (frames_written_ < frames_per_segment_) {
        return false;
    }
    // 此刻只结束当前卷，不预分配下一卷。下一帧到来后才知道新卷起始时间。
    endSegment();
    return true;
}

void RecordingSession::endSegment() noexcept {
    segment_.reset();
    frames_written_ = 0;
}

}
