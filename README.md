# 独立调试录像工具

从合成彩条或本地视频开始测试，不需要相机、串口、电控数据包或执行机构。这里的 `mode` 是测试输入；调试工具不识别目标，也不会运行原主程序。

## 构建

需要 CMake 3.22+、C++20 编译器、OpenCV 开发库（`core`、`imgproc`、`videoio`；有窗口时还需 `highgui`）和 FlatBuffers 25.2.10。使用设备已有的依赖；如果 FlatBuffers 已装在其他项目目录，可以给 CMake 传入那个安装前缀。仓库附带的 `scripts/setup_flatbuffers.sh` 可选，只安装到本仓库的 `.deps/`，不改系统或设备配置。

在仓库根目录运行：

```bash
cmake -S tools/recording_debug -B build-recording-debug
cmake --build build-recording-debug --parallel 2
```

没有图形环境时，可在第一条构建命令加 `-DDART_RECORDING_DEBUG_GUI=OFF`，只做无窗口测试。

## 不接电控的自动验收

```bash
bash scripts/check_debug_recording.sh
```

脚本用合成输入，打印 `PASS` 和临时输出目录。它验证：

| 测试 | 通过条件 |
| --- | --- |
| 默认关闭 | 未传 `--record` 时，模式 1 和 2 都不创建录像目录。 |
| 模式 0 | 已许可录像但指定模式 0，不产生 MP4、MCAP 或 CSV。 |
| 模拟停录 | 模式 2 一共回放 60 帧，第 30 帧后触发与窗口停录相同的操作；之后的帧不被记录，但回放继续到第 60 帧。 |
| 回读与日志 | 有同名 MP4 和 CSV；实际解码的帧数等于 CSV 中 `video_written=1` 的行数，卷内帧号从 0 连续编号。 |

在有桌面窗口的机器上，再验收真正的键盘输入：用 `bash scripts/debug_recording.sh --mode 1 --frames 1200` 打开合成预览，按一次 `F8`，确认回放继续、停录成品可播放，切换 `0/1/2` 后也不再开启录像。`S` 是备用停录键，`Q` 退出。

如果 MP4 无法使用，工具会提示切换 MCAP；这算后备录像可用，**不算 MP4 播放验收通过**。供帧开关对比及更多操作见[调试录像使用说明](docs/调试录像使用.md)。这些结果不代表真实相机帧率。

## 模拟包侧栏和一键测试

```bash
bash scripts/check_offline_protocol.sh
```

这项测试只需要 C++20 编译器，不依赖 OpenCV、桌面或电控。启动带窗口的预览时，右侧演示「正常 → 无效 → 恢复」，另显示固定的模拟回包。两组数据都只是显示，不用于录制决策或真实通信。样例含义和检查步骤见[离线协议验收](docs/离线协议验收.md)。
