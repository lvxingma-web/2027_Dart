#!/usr/bin/env bash
set -euo pipefail

# 「调试录像」快捷入口，只负责显式传入 --record，不启动原主程序。
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
debug_binary="$project_root/build-recording-debug/recording_debug"
if [[ ! -x "$debug_binary" ]]; then
    printf '%s\n' '未找到 recording_debug，请先构建独立调试录像工具。' >&2
    exit 1
fi
cd "$project_root"
exec "$debug_binary" --record "$@"
