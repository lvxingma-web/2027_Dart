#!/usr/bin/env bash
set -euo pipefail

# 使用合成帧跑独立入口；不打开相机/串口，不依赖电控数据。
repository="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
binary="$(realpath -- "${1:-$repository/build-recording-debug/recording_debug}")"
if [[ ! -x "$binary" ]]; then
    printf '找不到已编译的调试工具：%s\n' "$binary" >&2
    exit 1
fi
cd "$repository"
review_dir="$(mktemp -d "${TMPDIR:-/tmp}/dart-recording-check.XXXXXX")"
printf '验收输出：%s\n' "$review_dir"

for mode in 1 2; do
    "$binary" --headless --mode "$mode" --frames 4 --unpaced --output "$review_dir/off-$mode"
    [[ ! -e "$review_dir/off-$mode" ]]
done
printf 'PASS: 不带 --record 时，模式 1 和 2 都不创建录像目录。\n'

"$binary" --headless --record --mode 0 --frames 4 --unpaced --output "$review_dir/mode0"
[[ -z "$(find "$review_dir/mode0" -type f -print -quit)" ]]
printf 'PASS: 模式 0 不产生录像或 CSV。\n'

# 这里验证停录后的状态，不假装验证了真实窗口的 F8 键。
"$binary" --headless --record --mode 2 --frames 60 --fps 30 --stop-after 30 \
    --output "$review_dir/stop" | tee "$review_dir/stop.log"
grep -q '^frames=60 ' "$review_dir/stop.log"
mapfile -t clips < <(find "$review_dir/stop" -type f -name '*.mp4')
if (( ${#clips[@]} != 1 )); then
    printf 'MP4 验收未通过：预期 1 个成品，请检查日志和 MCAP 后备文件。\n' >&2
    exit 1
fi
clip="${clips[0]}"
csv="${clip%.mp4}.csv"
[[ -s "$csv" ]]
[[ "$(find "$review_dir/stop" -type f -name '*.csv' | wc -l)" -eq 1 ]]
written="$(awk -F, '
    NR == 1 { if ($1 != "frame_id" || $9 != "video_written") exit 1; next }
    $1 < 1 || $1 > 30 || $3 != 2 { exit 1 }
    $9 == 1 {
        if ($10 != written || $11 != "written") exit 1
        ++written
    }
    END { if (!written) exit 1; print written }
' "$csv")"
printf 'PASS: 回放到第 60 帧，停录后的帧未进录像或 CSV。\n'

reopen="$("$binary" --headless --input "$clip" --frames 60 --unpaced --output "$review_dir/reopen")"
[[ "$reopen" == "frames=$written "* && ! -e "$review_dir/reopen" ]]
printf 'PASS: 重新解码 %s 帧，与同名 CSV 一致。\nMP4: %s\nCSV: %s\n' "$written" "$clip" "$csv"
