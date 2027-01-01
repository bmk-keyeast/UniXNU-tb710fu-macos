# TB710FU 实时视频编码与主机验证

TB710FU 沿用本机 Iris 3.3 的 AVC 与 HEVC 编码器。该补丁减少编码样本打包的分配和复制，补齐时间戳与属性查询，处理部分失败后无法再提交下一帧的问题。主机测试可以验证协议和边界。平板硬件编码、实时通话、画质和端到端延迟均需在实机验收。

## 来源与适用范围

- 对照 [OPD2515 #181 的 f4ff6db](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/commit/f4ff6db3dac7e27a785eedad8ee604d88bdfd981)，参考版本为 [c15a461](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release/tree/c15a461978e069359381225f837eecbca5990d6c)。核对了 `board/opd2515/package/qcom_iris/kernel/VtHost.cpp`、`VtWire.h` 以及 `tests/video_host_test.cpp` 中的协议与样本。来源许可为 [BSD-2-Clause-Patent](../package/Tb710fuIris/LICENSE.OPD2515)，保留 UniXNU 和 OPD2515 贡献者归属。
- 本机的 `scripts/build-tb710fu-iris.py` 会复制 `package/Tb710fuIris/qcom-iris` 下的源码，然后依次叠加 `caihong-hfi-queues.patch` 和 `caihong-vpu33.patch`。后者打开编码设备与 `VtEncoder`，并引入对齐后的 NV12 行跨度和扫描行数。审查与编译时都要核对叠加后的源码。
- 保留 `com.unixnu.videoencoder.iris.avc`、`.hevc` 和现有设备探测。只列出本地可配置的 H.264 Baseline、Main、High 与 HEVC Main 自动级别。保留已有的 `VtEncoderOptions` 批量校验、色彩、几何、功耗、优先级和分层 P 帧策略。

## 应用可用的接口

1. 在 `epfr` 或第一次提交帧前配置 `RealTime=true`、`AllowFrameReordering=false`、目标码率、帧率与 `MaxFrameDelayCount`。本机 `IrisMedia.cpp` 在实时模式或设置码率上限时选择 CBR，B 帧数固定为零。延迟上限设为 0 时，主机只允许一个未完成的输入请求。调用端须等上一帧完成后再提交，这个选项本身无法保证零毫秒延迟。
2. `encs` 提供 `VTSupportedProfileArray`。`esup` 的 `SupportedValueList` 与本地属性校验共享同一组 profile。只允许逐行画面 `FieldCount=1` 和 `OutputBitDepth=8`。请求其他值会返回 `-12902`，同批其他属性也保持原值。
3. `esav` 返回 `,pro`，包括 `AverageBitRate`、`ExpectedFrameRate`、`MaxKeyFrameInterval` 和 `MaxKeyFrameIntervalDuration`。与 `ecop` 一致，码率受 `DataRateLimits` 限制，分数帧率和时长沿用本地 Q16 精度。间隔值反映会话属性，固件实际 GOP 由 `IrisEncodeOptions::keyPeriod()` 计算。
4. 现有硬件控制在开流前生效，运行中请求变更仍返回 `-12901`。本机 `IrisMedia` 没有向 VT 主机开放逐帧选参考图、动态限码率或请求 IDR 的接口。未声明 Apple AVE、`EnableLowLatencyRateControl`、Main10、任意像素吞吐上限或完整 RTVC 能力，未填充虚构参考帧、SWRC 数据或额外 NAL。依赖这些扩展的应用仍可能回退到其他编码路径。

## 样本与故障处理

- `VtEncodedSample.h` 将 Annex B 直接转换到最终 `sbuf/sdat`。最短三字节起始码加一字节 NAL 变为四字节长度加一字节数据，因此样本容量按输入字节数的 125% 加 4096 字节元数据和首片头预留，先用 64 位算术检查容量。超过 64 个短起始码也不会截断尾部切片。
- `Eemt` 保持每片最多 16 KiB。首片前保留 160 字节，后续片头覆盖已经同步入队的字节。依赖 `VtParavirt.cpp::sendToGuest` 在返回前调用 `IOSharedDataQueue::enqueue` 复制消息。若以后改成异步保留调用方指针，必须同时调整片头复用策略。正常帧的样本和分片合计使用一次临时堆分配，省去了 AVCC 临时区和独立消息缓冲区。输入 IOSurface 到 NV12、NAL 到样本及共享队列入队仍会复制。
- 单个关键帧可超过 256 KiB 共享队列。入队失败时重试原片，所有片共享一个重试期限。实时模式按一个期望帧周期计算，普通模式用 `FinishMs`。停止或超过期限后结束尝试并记录失败，不再把剩余片拼成成功输出。最终请求仍沿用现有最长 2 秒的应答等待。队列拒绝重试会增加传输层的丢弃尝试计数。
- `stia` 中 DTS 与 PTS 的四个 CMTime 字段一致，依赖硬件禁止 B 帧。若以后引入重排，须同时实现独立解码时间。HEVC 从 SPS 去除防竞争字节后提取 profile、tier 和 level，并保留原始参数集及其时间层信息。参数集改变后重新发送 `Efds`。参数集仍有单项 256 字节上限。
- 接收输入前按平面检查高度、行跨度和最后一行是否越界。映射或入队失败、带错误标记的输入或输出、超长 CAPTURE、无内存时回报丢帧并回收相应帧槽。无画面的独立参数集只更新描述，不消耗帧。检查错误位置时关注 `failed(80..86)`、`vt_host_frames_in`、`vt_host_frames_out` 和 `vt_paravirt_dropped`。

## 可复现的主机测试

在仓库根目录运行 `python3 scripts/run-host-tests.py`。其中两项 C++17 用例也可以单独使用 Clang 复核。

```sh
out=$(mktemp -d)
for name in rtvc annexb; do
  clang++ -std=c++17 -O2 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
    -Ipackage/Tb710fuIris/qcom-iris/kernel "tests/tb710fu_vt_$name.cpp" \
    -o "$out/$name" && "$out/$name" || exit 1
done
```

`annexb` 将按自然对齐的 64 位字扫描与逐字节扫描作差分比较，覆盖 27,680 个访问单元和头尾保护页。短起始码和尾部使用逐字节读取。可在主机上单独运行 `"$out/annexb" --bench` 对比耗时。

`rtvc` 通过时打印 `TB710FU VideoToolbox encoder wire tests passed`。覆盖两种编码器的属性与回滚、分数时长、DTS、独立及变更参数集、HEVC 转义和时间层、256 个短切片、超长描述记录、短缓冲区、平面边界、16 KiB 分片边界及丢帧回复。要检查实际内核，还需按项目构建流程编译应用两层补丁后的 Iris。

## 实机验收

1. 各创建 AVC 和 HEVC 的硬件编码会话，记录实际编码器 ID、`UsingHardwareAcceleratedVideoEncoder` 及属性。分别验证 1280×720 和 1920×1080、30 fps，并用 30000/1001 检查分数帧率。验证无编码设备时不会报告硬件成功。
2. 对相同输入、码率和电源条件，比较改动前后首帧耗时、提交到回调的中位数和 P95、每秒成功帧数、丢帧、CPU 与温度。分别运行普通模式与实时模式，并在实时模式测试延迟上限 0 和 1。解码输出检查画面、关键帧、DTS、音画同步和超过队列容量的关键帧。
3. 反复执行启动、提交、`ecfr`、停止和重建。在可注入故障的测试构建中覆盖映射失败、队列短时饱和、停止时来不及回复和内存分配失败。要求一帧最多一个完成通知，正常恢复后新帧可再次进入，停止不会遗留等待或死锁。
4. 在实际视频通话客户端确认选用的编码器和回退情况。以对端收到连续可解码画面、音画同步及实测延迟为验收依据。
