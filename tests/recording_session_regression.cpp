// Phase 1 的独立回归程序：直接测试 RecordingSession.hpp/.cpp，
// 用模拟模式、采集时刻和写入确认验证文件管理，不运行 Capture 或主程序。
#include "RecordingSession.hpp"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using dart::recording::RecordingSegment;
using dart::recording::RecordingSession;

// 固定两个启动时刻，让目录名和相对时间的预期值不受实际启动时间影响。
const auto wall_start = std::chrono::system_clock::time_point{};
const auto tick_start = RecordingSession::Clock::time_point{} + 100s;

// 每次测试使用自己的临时目录，避免覆盖实际录像或上一次测试的文件。
class ScratchDirectory {
public:
    ScratchDirectory() {
        const auto parent = fs::canonical(fs::temp_directory_path());
        const auto stamp = RecordingSession::Clock::now().time_since_epoch().count();
        for (std::size_t suffix = 0; ; ++suffix) {
            const auto candidate = parent / ("dart-recording-test-" + std::to_string(stamp)
                                               + "-" + std::to_string(suffix));
            if (fs::create_directory(candidate)) {
                path_ = candidate;
                break;
            }
        }
    }
    ScratchDirectory(const ScratchDirectory &) = delete;
    ScratchDirectory &operator=(const ScratchDirectory &) = delete;

    ~ScratchDirectory() {
        std::error_code error;
        const auto resolved = fs::canonical(path_, error);
        // 只清理本次创建的临时目录；路径若已重定向就不递归删除。
        if (!error && resolved == path_) {
            fs::remove_all(path_, error);
        }
    }

    const fs::path &path() const { return path_; }

private:
    fs::path path_;
};

void require(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

// offset 是模拟帧相对启动的时刻；该辅助函数只用于应当返回录像段的场景。
RecordingSegment segmentAt(RecordingSession &session, std::chrono::milliseconds offset) {
    const auto segment = session.segmentForFrame(tick_start + offset);
    require(segment.has_value(), "Expected a recording segment");
    return *segment;
}

// 验证 0→1→2→1→0：路径跟随模式，同模式不重开，重进同模式则开新段。
void testModeSwitching(const fs::path &root) {
    RecordingSession session(root, wall_start, tick_start);
    require(!session.segmentForFrame(tick_start), "Mode 0 must not allocate a segment");
    require(session.setMode(1), "Expected entry into mode 1");
    const auto first = segmentAt(session, 1250ms);
    require(first.stem == session.directory() / "mode_1" / "t000000001250ms_0001",
            "Mode 1 path or relative start time is wrong");
    require(!session.setMode(1), "Repeated mode sample must not split a segment");
    require(segmentAt(session, 1300ms).stem == first.stem, "Active segment changed unexpectedly");

    require(session.setMode(2), "Expected transition to mode 2");
    const auto second = segmentAt(session, 2000ms);
    require(second.stem == session.directory() / "mode_2" / "t000000002000ms_0002",
            "Mode 2 must use its own directory and the same startup clock");
    require(session.setMode(1), "Expected return to mode 1");
    const auto third = segmentAt(session, 2750ms);
    require(third.stem.parent_path() == first.stem.parent_path(), "Mode directory must be reused");
    require(first.stem.filename() < second.stem.filename() && second.stem.filename() < third.stem.filename(),
            "File names must sort in startup-time order across modes");
    require(session.elapsed(tick_start + 2750ms) == 2750ms, "Switching modes must not reset elapsed time");

    require(session.setMode(0), "Expected exit to mode 0");
    require(!session.segmentForFrame(tick_start + 3000ms), "Mode 0 must stop issuing segments");
    session.setMode(1);
    const auto fourth = segmentAt(session, 4000ms);
    session.setMode(0);
    session.setMode(1);
    require(segmentAt(session, 4001ms).stem != fourth.stem, "Even a frame-free exit must end the old segment");
    require(session.setMode(99), "Unknown mode must exit recording");
    require(!session.segmentForFrame(tick_start + 5000ms), "Unknown modes must not record");
}

// 将上限缩成 2 帧。不调用 markFrameWritten 模拟跳过或未写入，
// 同时验证旧卷的写入确认不会被记到新卷。
void testRotation(const fs::path &root) {
    RecordingSession session(root, wall_start, tick_start, 2);
    session.setMode(2);
    const auto first = segmentAt(session, 0ms);
    require(!session.markFrameWritten(first.index), "One successful write must not close a two-frame segment");
    require(segmentAt(session, 0ms).index == first.index, "An unwritten frame must not rotate the segment");
    require(session.markFrameWritten(first.index), "The second successful write must close the segment");

    const auto next = segmentAt(session, 0ms);
    require(next.stem == session.directory() / "mode_2" / "t000000000000ms_0002",
            "Rotation in the same millisecond must still allocate a new sorted path");
    bool stale_rejected = false;
    try {
        session.markFrameWritten(first.index);
    } catch (const std::logic_error &) {
        stale_rejected = true;
    }
    require(stale_rejected, "A late write must not count toward the new segment");
    require(!session.markFrameWritten(next.index), "Rotation must reset the successful-write count");
}

// 两次运行故意传入同一秒的启动时间，检查运行目录不会重用。
void testRunDirectories(const fs::path &root) {
    RecordingSession first(root, wall_start, tick_start);
    RecordingSession second(root, wall_start, tick_start);
    require(first.directory() == root / "run_19700101T000000Z_0001", "Unexpected run directory format");
    require(second.directory() == root / "run_19700101T000000Z_0002", "Same-time runs must not share a directory");
    require(fs::is_directory(second.directory() / "mode_1") && fs::is_directory(second.directory() / "mode_2"),
            "Mode directories must exist before writing");
}

// 帧数上限无效时，应在创建任何录像目录前拒绝它。
void testBadFrameLimit(const fs::path &root) {
    bool limit_rejected = false;
    try {
        RecordingSession session(root, wall_start, tick_start, 0);
    } catch (const std::invalid_argument &) {
        limit_rejected = true;
    }
    require(limit_rejected && !fs::exists(root), "A zero limit must be rejected before creating directories");
}

}

int main() {
    try {
        ScratchDirectory scratch;
        testModeSwitching(scratch.path() / "modes");
        std::cout << "PASS: mode transitions and relative names\n";
        testRotation(scratch.path() / "rotation");
        std::cout << "PASS: successful-frame rotation and stale write rejection\n";
        testRunDirectories(scratch.path() / "runs");
        std::cout << "PASS: unique run directories\n";
        testBadFrameLimit(scratch.path() / "invalid");
        std::cout << "PASS: invalid frame limit\n";
    } catch (const std::exception &error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
