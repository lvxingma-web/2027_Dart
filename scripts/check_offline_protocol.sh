#!/usr/bin/env bash
set -euo pipefail

# 只构建内置模拟包测试，不链接 OpenCV、串口或原主程序。
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
scratch="$(mktemp -d "${TMPDIR:-/tmp}/dart-mock-packets.XXXXXX")"
trap 'rm -f -- "$scratch/offline_protocol_regression"; rmdir -- "$scratch"' EXIT

"${CXX:-g++}" -std=c++20 -Wall -Wextra -Wpedantic -Werror \
    -I"$project_root/tools/recording_debug" \
    "$project_root/tools/recording_debug/MockPacketPreview.cpp" \
    "$project_root/tests/offline_protocol_regression.cpp" \
    -o "$scratch/offline_protocol_regression"
"$scratch/offline_protocol_regression"
