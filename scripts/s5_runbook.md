# S5 实验手册：profile 参数包与码率/画质

S5 回答的是「同一份内容、同一条链路下，哪套编码参数在**同等画质**下花更少码率、在**同等码率**下画质更稳」。
它衡量的是编码—传输链，不衡量操控跟手；跟手看 `Send egress frame age` 与视口回环那条链，两者一起读。

## 一、谁是发送端：本机当被控端

profile 参数只对发送端生效，日志也在发送端：

| 症状 | 只可能在 |
| --- | --- |
| `DXGI capture path` / `Send egress frame age` / `frame_bytes` | 被控端 |
| 画面观感、PSNR、视口卡顿 | 控制端 |

所以：**这台开发机当被控端，另一台电脑当控制端。** 反过来会让最需要观测的一半（发送侧）变得不可观测。

LAN 直连模式由 `ConfigCenter::IsIpDirectEnabled()` 门控（见 `apps/desktop/src/gui/runtime/lan_runtime.cpp:25`），
同网段两台机不需要服务器；第一次跑之前先在两端设置里打开 IP 直连。

## 二、内容与动作（必须固定）

发送端全屏播放一段 1080p60 测试片段，三段各 20 秒：

1. **静止**：一张带细节的静态图（文字/图表），考验「不变化时能不能省码率」；
2. **滚动**：全屏文本横向滚动，考验「小面积持续变化」；
3. **播放**：合成图案视频（圆环/噪声），考验「整屏高频变化」。

控制端按同样的动作序列执行（秒表或 AutoHotkey），不要用「随便动动鼠标」——那会让每轮内容不可比。

## 三、网络条件

| 档位 | 做法 | 用途 |
| --- | --- | --- |
| 干净 LAN | 同路由器有线千兆，不开整形 | 基线，先确认 harness 能复现差异 |
| 中等 | 被控端跑 `clumsy`：80 ms 延迟 + 1% 丢包 | 日常办公网络 |
| 较差 | 网关盒 `tc qdisc add dev eth0 root netem delay 200ms loss 5%` | 两端都在网关后面，双向可控 |

> `clumsy` 只整形本机流量，但被控端的出方向正是要测的方向，够用。要同时控双向就上网关盒。

**每轮必须重启被控端**：九个旋钮只在进程启动时读一次，`s5_capture.ps1` 检测到已有 CrossDesk 在跑会直接拒绝。跑之前把托盘里的 CrossDesk 完全退出（`crossdesk_session_helper` 由服务拉活，不必手动处理）。

## 四、跑一轮

```powershell
# 1) 开始录制（控制端）：1:1 视口，无缩放、无光标、无 HUD
#    OBS 或： ffmpeg -f gdigrab -framerate 60 -i desktop -c:v libx264 -qp 0 capture.mkv

# 2) 被控端按 profile 拉起并抓日志
cd D:\Work\Workspaces\crossdesk\crossdesk
.\scripts\s5_capture.ps1 -Profile short-gop -Seconds 60

# 3) 算画质（控制端或任意有 ffmpeg 的机器）
.\scripts\s5_quality.ps1 -Source source_1080p60.mp4 -Capture capture.mkv -Duration 60 -Segments 3
```

`-Profile` 内置三套：`default`、`short-gop`、`smooth-pacer`（见脚本内 `$profiles`）。
自定义取值直接调脚本参数，如 `-Env CROSSDESK_TRANSPORT_PACER_BURST_INTERVAL_MS=5`。

## 五、矩阵与样本量

- profile × 网络档 × 3 次 × 60 秒；
- **先只跑**：干净 LAN × (`default`, `short-gop`) × 1 次。这一步只验证 harness，不产出结论；
- 确认能复现差异后，再补网络档与第三次重复。

每一轮都要在同样的内容段上比较，否则码率差异里混着内容差异。

## 六、读什么

```powershell
.\scripts\latency_report.ps1 -Path s5\short-gop\<ts>\segment.log
```

| 指标 | 判读 |
| --- | --- |
| `frame_bytes` 的 p50/最大值 | 码率是否真的被压住 |
| `Send egress frame age` 的 p95 | 参数改动有没有伤害延迟 |
| `DXGI capture path` 的 `convert_avg_us` | 画质提升是不是拿采集侧 CPU 换来的 |
| `Awaiting keyframe` 的 p95 | 短 GOP 是不是把恢复时间压下去了 |

## 七、常见的坑

0. **日志位置**：应用写 `%LOCALAPPDATA%\CrossDesk\logs\crossdesk.log`；仓库里的 `logs\` 是别的进程留下的副本，别拿错。服务与 helper 各有自己的日志（`build\windows\x64\release\logs\service\`、`...\session_helper\`）。
1. **视口缩放**：控制端窗口不是 1:1 时，PSNR 里缩放误差会盖过编码误差。跑之前确认窗口大小 = 源分辨率。
2. **光标**：GPU 合成光标开着时视口里会多一块，PSNR 会莫名掉。实验期间关掉光标合成或让光标移出画面。
3. **HDR**：HDR 会话的色彩转换会污染数字，单独一轮，别和 SDR 混。
4. **帧对齐**：两端都用固定时长截取，别用「从开始到结束」，否则会差出半帧到几帧，PSNR 抖动比差异还大。
5. **日志滚动**：`logs\crossdesk.log` 会被追加写，脚本按「开始前的文件长度」截取本段，别手工复制全文。
6. **PSNR 单指标下结论**：编码参数变好时 PSNR 可能只动 0.3 dB，而卡顿改善 200 ms——先定验收口径再跑。
