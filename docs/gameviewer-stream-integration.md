# GameViewer 视频流技术接入 CrossDesk 实施路线

本文基于对 `GameViewer/bin/streamer.dll`（19.5 MiB，PDB：`nrd-streamer`，win-x64 Release）的静态逆向（字符串/RTTI/PE 导入导出表/Ghidra 反编译）、`uuyc_4.50.0.apk` 的静态拆包，以及与 CrossDesk 现有 MiniRTC 源码（`deps/submodules/minirtc`）的逐项对照，给出把 GameViewer 的"低延迟 + 高清晰度"视频传输能力与端侧体验落入 CrossDesk 的实施路线。

> **本版（v33，2026-12 第三十二轮"S4/S6/E1-c 收口与实测"后）变更摘要**
> 1. **撤回"完整帧超车"**：接收端有成型的"放弃即等 IDR"契约（`awaiting_keyframe_`），超车会把参考链断裂的 P 帧喂给解码器。S1 重定义为**同步点契约**。
> 2. **新增 S1（同步点契约）**：`is_keyframe` 只认 NAL type 5，而 intra-refresh / LTR 恢复帧都是 P 帧 —— 不先修契约就上 S3 会"丢一次包冻 50 秒"。
> 3. **S2 换旋钮**：决定尾延迟的是 `hard_deadline`（下限 350 ms）而非 `soft_deadline`；hard 与 NACK 重试表必须成对下调。
> 4. **S3 降级 OpenH264 LTR**：上游 openh264 在 `SCREEN_CONTENT_REAL_TIME` 下强制关闭 LTR，需 fork wels（= GameViewer 的做法），成本远超"兜底"。
> 5. **优先级重排为 P0-P3 三轨**，保留全部既定范围（视频清晰度/延迟、安卓叠加层、手柄、光标、DPI 等），仅调整批次。
> 6. **第三轮（v3，系统负载核算）**：新增的负载项逐条核实——"输出帧率跟随输入"与"日志轮转上限"其实已实现（撤销）；"H264 SPS/PPS tracker"的省 CPU 论证不成立，改判为 S1 的能力件；"软解钳制"改做法（openh264 无 lowres）；负载项独立为 **P4/S7** 轨。
> 7. **第四轮（v4 → v5，GameViewer 侧证据复核）**：`frame_is_keyframe`/`enable_intra_refresh`/RFI 三处字符串在 streamer.dll 中 0 命中（RFI 的 18 次是 `allOrFirstTier` 等大小写误配）——**GameViewer 并没有 NVENC intra-refresh 路径**，其丢包恢复全在 fork-wels LTR（`WelsBuildRefListScreen`/`bIsSceneLTR`/`uLTRSentNum`）；S3 选 intra-refresh 是 CrossDesk 依据 MiniRTC 现成旋钮（`NvEncoderCLIOptions.h:706`）的**等效推导**而非移植，已在 §2/§4.2 标注证据来源与归因预案；E6 `toolbar_*` 键数 108 → **149**（distinct 重测）。
> 8. **第五轮（v5 → v6，硬件路径恢复能力补查）**：`enableLTR`/`enableIntraRefresh`/`NvEncLTR` 在 `streamer.dll` 同样 0 命中，而 `ForceIntraFrame`/`IDR_INTERVAL`/`uiIntraPeriod` 在场 —— GameViewer 的**硬件路径既无 LTR 也无 intra-refresh**，丢包恢复只有"按需 IDR + 动态改 IDR 周期"。故 S3 无参考实现、属首创，加 **1-3 天 spike gate**；同时修正 S2 的交付目标与 S3 的验收门槛（原"卡顿 P95 ≤300 ms"错挂在 S2）。
> 9. **第六轮（v6 → v7，文档与代码对齐）**：把 §4.2 S1 的行号锚点全部改写为当前树实况（`IsH264KeyFrame` 在 `:52`、放弃在 `:1460-1462`、置位在 `:1508`、丢 delta 在 `:1422-1431`、放行判定在 `:1432-1433`）；把"同步点信号走 SDP / 应用层信令"的旧描述改回已选定的 **RTP 头扩展**（并说明因此不再需要 `libs/wire` 版本协商）；旋钮计数 8 → **9**（补 `recovery_epoch_extension`）；S2 的"等放弃 ≥350 ms"标注为旧公式、配对公式现行 150-600 ms；新增**「已落地但未验证」清单**（两字节扩展从未上过真实链路、epoch 目前只挂帧不参与放行、S1-B1 单测未写）。
> 10. **第七轮（v7 → v8，给清单第 1 条补证据）**：`minirtc/tests/` 没有任何构建入口，所谓"有测试目录"并不等于能跑；本轮新增 `minirtc_recovery_epoch_test`（xmake target，`set_default(false)`）+ `tests/rtp_packet/recovery_epoch_test.cpp`，23 条断言全过；写用例时暴露并修掉一个真实缺陷——两字节扩展的填充是**字节级**的，原实现只在 `id==0 && len==0` 时前进一字节，遇到单字节 `0x00` 填充会把下一字节当长度误读，已改为 `if (id == 0) { ++offset; continue; }`（RFC 5285 §4.3）。仍未验证：没有抓过真实报文，闭环只覆盖"自写端 ↔ 自读端"。
> 11. **第八轮（v8 → v9，S3 spike gate 实跑：否定结论）**：`enableIntraRefresh` 在 ULL + CBR + 1080p60 包络下初始化成功、`idrPeriod` 也确实生效，但三个开启变体与关闭组的帧字节与 `intraMBCount` **无可区分差异**（差 <1%），且 `intraMBCount` 在关闭组也报 ~7600/8160（与 2.7 KB 帧长矛盾 ⇒ 该字段在本机不可信）。**S3 门禁按未通过处理、暂不排实现**；两条 intra-MB 度量（`LOCK_BITSTREAM::intraMBCount`、`nvEncGetEncodeStats`）在本机均不可用（后者 90 帧全部查询失败）。随后补做**解码侧判据**并定案：NVENC 编 60 帧、整帧丢第 10 帧、openh264 解码比对 PSNR，`ir=off` 与 `ir=on(period=20)` 的逐帧轨迹**完全一致**（17.7 dB 平均、50 帧无一帧恢复）⇒ intra-refresh 根本没生效，S3 的 NVENC 路径判死；剩 S1-A 短 GOP + 按需 IDR 或换注入点（逐帧 `NV_ENC_PIC_FLAG_FORCEINTRA`）。
> 12. **第九轮（v9 → v10，S1-A 短 GOP 锚落地）**：S3 判死后 S1-A 是唯一兜底，但代码里没有产品侧可配的短 GOP——只有环境变量。本轮新增持久化配置 `screen_keyframe_interval_s`（2-5 s 钳制，0 保持默认），`ApplyTransportTuning()` 把它换算成帧数并打日志；链路端到端核实（`MiniRtcParams.keyframe_interval_frames` → `minirtc_inner.cpp:79` → `ice_transport_controller.cpp:115-117`）。局限：改值需重连会话，且暂无 UI 入口。
> 13. **第十轮（v10 → v11，E1-b 去掉采集侧重复拷贝）**：审计里排第 ② 的“多余 memcpy”已落地——给 `CapturedNv12FramePool` 加 `Acquire()`（只 `resize` 不拷贝），`ScreenCapturerDxgi::ConvertFrame()` 直接 `ARGBToNV12` 写进池化帧，`CopyFrom` 退化为 `Acquire + memcpy`；两个调用点改为把产出帧直接交给 `cached_cpu`。编译通过（`crossdesk` 47.6s），按审计估算省 0.4-0.6 ms/帧，**实机未验证**（需真实会话看 `Send egress frame age`）。
> 14. **第十一轮（v11 → v12，给池化帧补可运行用例）**：E1-b 把“写进池化缓冲”变成热路径后，池的布局与回收语义只剩编译期保证。新增 `apps/desktop/tests/captured_nv12_frame_pool_test.cpp`（target `captured_nv12_frame_pool_test`，独立 `main()`）用 33 条断言覆盖：描述符 Y/UV 平面指针与 stride、`Acquire`/`CopyFrom` 对奇数与零尺寸的拒绝、短源缓冲拒绝、`max_cached_buffers=1` 时的缓冲复用（指针相等）、`copy_to_nv12` 往返与短目标拒绝、`retain`/`release` 配平。`xmake -y -j 12 captured_nv12_frame_pool_test` → build ok 1.25s，运行 `all 33 checks passed`。仍**没有**覆盖 `ConvertFrame` 的 D3D 段（需设备与桌面），所以"实机帧龄"这一条依然待真实会话。
> 15. **第十二至十四轮（v12 → v15，E1-c GPU 侧光标合成）**：按审计第 ① 项分三层落地——① `cursor_composite_rect.h` 的坐标/裁剪决策（32 条断言）；② `cursor_bitmap_renderer.h/.cpp` 把光标画进 BGRA（单色光标用 `DI_MASK` 反转 alpha，19 条断言）；③ `cursor_composite_renderer.h/.cpp` 用 D3D11 全屏三角 + alpha 混合把光标贴进渲染目标（WARP 下 17 条断言）。本轮把它接进采集路径：`DxgiNv12Frames::Init()` 为 `source_` 建 RTV 并初始化合成器，`Convert(texture, plan, bitmap)` 在 `CopyResource` 之后、`VideoProcessorBlt` 之前合成；`ScreenCapturerDxgi` 在 `CROSSDESK_GPU_CURSOR=1` 时对"光标可见"的帧改走 GPU，默认关闭。**已知局限**：光标移动时仍要 CPU 回读（未保留"干净桌面纹理"），HDR/旋转未适配，收益需要真实会话用 `Send egress frame age` 对比。
> 16. **第十五轮（v15 → v16，把 BGRA→NV12 拆成并行分带）**：审计第 ③ 项"`ARGBToNV12` 移出采集线程"的轻量版——不搬线程，而是把整帧转换按偶数行切成最多 4 条带并行（`apps/desktop/src/screen_capturer/nv12_convert.h/.cpp`，`ConvertBgraToNv12Parallel()`），`ScreenCapturerDxgi::ConvertFrame()` 改走它。用例 `apps/desktop/tests/nv12_convert_test.cpp`（21 条断言，与单线程参考逐字节比较，含奇数高/空指针/奇数宽拒绝与 stride 大于宽度）。`crossdesk` 构建 ok 44.9 s。**未验证**：每帧起线程的开销与内存带宽上限下的实际收益。
> 17. **第十六轮（v16 → v17，采集段分段计时）**：第十五轮实测把"`ARGBToNV12` 是大头"推翻，嫌疑转到 `Map` 回读与纹理上传，但采集器只有一个合并的 `convert_avg_us`。`ScreenCapturerDxgi` 现在按 5 s 窗口分别输出 `rotate_avg_us`/`cursor_avg_us`/`nv12_avg_us` 与 `map_miss_percent`（`Map` 返回"仍在绘制"的比例），让"回读是主要成本"这条能被同一行日志证实或证伪。
> 18. **第十七轮（v17 → v18，构建口径与上传段计时）**：默认 `USE_CUDA=false`，本机 `minirtc` 根本不编译 NVENC 源，只有 CI 发布构建带 `--USE_CUDA=true`——E1/S3 的 NVENC 结论适用范围因此被限定；同时给 `NvEncoderD3D11::Upload` 补了 `avg_us` 打点。
> 19. **第十八轮（v18 → v19，日志读法）**：新增 `scripts/latency_report.ps1`，把 S0/S1/S2/E1 的六种打点行收成一段输出；补 §4.5 的"读法"表（含 `samples × 帧率` 的对照法），并修正第九轮误用的二级标题。
> 20. **第十九轮（v19 → v20，GPU 路径的适用边界）**：GPU 直通路径补上 HDR 条件（原先只排除旋转），HDR 输出改为打日志并回落 CPU 路径——否则 HDR 屏会把未做色调映射的画面直接编码出去。
> 21. **第二十轮（v20 → v21，光标-only 帧的 GPU 重合成）**：指针在未变化的桌面上移动时不再整帧回读——`Recomposite()` 复用上一帧的桌面副本，只重画光标并重新 Blt；失败才回落到回读。
> 22. **第二十一轮（v21 → v22，首帧第一段打点）**：接收侧记首个 RTP 包到第一帧交给解码器的耗时（`First frame: wire_to_frame`），S6 的首帧时间从此可以拆段归因。
> 23. **第二十二轮（v22 → v23，发送侧首帧）**：记"首帧提交 → 编码完成"的冷启动耗时（`First frame: submit_to_encode`），首帧账本四段齐（建链/编码冷启动/线上/呈现）；顺带记下 Windows 编码器不写 `EncodedTimestamp` 这个坑。
> 24. **第二十三轮（v23 → v24，建链段打点）**：`Link setup: ice=…ms dtls=…ms total=…ms relay=…`，首帧账本四段全部有读数；同时记下"dtls 会随断网清零、ice 不会"这个不对称。
> 25. **第二十四轮（v24 → v25，读日志脚本补首帧/建链）**：`latency_report.ps1` 认到八种行，新增 "link setup" 与 "first frame" 两段输出；同时把 §4.5 的"五处/六行"口径改成"八处/八行"。
> 26. **第二十五轮（v25 → v26，ICE 尝试计数）**：`ICE path usable: checks=… selected_pairs=…` + `Selected ICE path` 追加 `attempt=/since_start=`，区分"打洞失败"与"只给了 relay"；脚本同步认这行。
> 27. **第二十六轮（v26 → v27，候选类型汇总）**：`ICE candidates ready: local … | remote …` 按 host/srflx/prflx/relay 计数，补齐"试了哪些"的上一级问题——"双方各自给了哪些"。
> 28. **第二十七轮（v27 → v28，代次铺满全帧）**：代次从"只打关键帧"改为"每帧都打、关键帧才自增"，接收侧在放行时比较并打 `Recovery epoch N released`；放行判定仍只认 IDR，先拿证据。
> 29. **第二十八轮（v28 → v29，代次切换计时）**：`Recovery epoch N released` 追加 `waited_ms`，脚本报 `avg_wait_ms`；"换 IDR 要等多久"从感觉变成数字。
> 30. **第二十九轮（v29 → v30，等关键帧的 P95）**：接收侧保留最近 64 次等待时长，日志追加 p50/p95；S1 验收里"P95 ≤ 2 s"从此可直接读出。
> 31. **第三十一轮（v31 → v32，S5 实验手册）**：新增 `scripts/s5_runbook.md` 与 `s5_capture.ps1`/`s5_quality.ps1`，把"本机当被控端、日志在 AppData、每轮必须重启"写死；顺带修正 `latency_report.ps1` 示例路径。
> 31. **第三十轮（v30 → v31，E1 第 ④ 项收口）**：`PrefersCpu()` 保留并计数，`DXGI capture path` 行尾 `driver_cpu=` 说明这条回退是否还在触发。
> 32. **第三十二轮（v32 → v33，S4/S6/E1-c 收口与实测）**：S4 旋钮收口——openh264 线程数按 `min(clamp(像素/1.5M,2,4),核数/2)`、`encoder_min_qp`/`encoder_max_qp`（0=内置 18/34，clamp[10,51]）；WMF 硬编在 CBR 下不接受 QP 上限，被忽略的旋钮现在显式打 `WMF hardware encoder ignores QP range`。S6 新增 `PreCreateVideoEncodersOnReady()`：transport ready 即在 task queue 里预建 MFT/NVENC，把激活挪出首帧路径（`SubmitMediaFlowToChannel: wait_ms` 相应下降）。E1-c GPU 光标合成**默认开启**（`CROSSDESK_GPU_CURSOR=0` 才回 CPU），并新增归因计数 `DXGI gpu-cursor gate: skips[disabled={} no_gpu_frames={} unsupported={} intel_demand={} plan_failed={} bitmap_failed={}]`。**首次实测（4K@60 光标场景，SYSTEM unattended 日志）**：`DXGI: cursor compositing mode: gpu`、`DXGI capture path: gpu_frames=1811 cpu_frames=0 gpu_percent=100.0 driver_cpu=0 avg_us=638`（对照旧 CPU 路径 cpu_frames=300、每帧回读+转换 4-8 ms）、gate skips 全 0、`Send egress frame age avg=12.5 p95=19.9`。日志位于 `%LOCALAPPDATA%\CrossDesk\logs\unattended\`（SYSTEM 侧即 systemprofile 同路径），`wsl-tools\copy_system_log.cmd` 一键拷出。

## 1. 结论摘要

- **GameViewer 的视频栈 = 深度定制的 libwebrtc fork**（`media/`、`modules/`、`pc/`、`p2p/` 上游目录结构 + 私有补丁文件），双端角色（`ControlledSession` 推流 / `ControllerSession` 拉流）编在同一个 dll 里，对外只有 2 个 C 导出（`ExchangeControlledInterface` ord2、`ExchangeControllerInterface` ord3，返回 `.data` 全局单例句柄）。
- **CrossDesk/MiniRTC 已覆盖 GameViewer 能力面的 ~60%**：KCP 可靠数据通道（`ikcp`）、GoogCC 主链（`delay_based_bwe`/`trendline_estimator`/`loss_based_bwe_v2`/`probe_*`/`alr_detector`）、OpenFEC RS 编码（`fec/`）、pacer 侧 FEC/RTX 预算记账、NvEnc D3D11 输入（`NvEncoderD3D11`）、D3D11VA 解码 + 解码纹理输出（`MiniRtcNativeVideoFrameD3D11DecodedNv12=6`）、`MaintainResolution` 降级偏好、`ScreenContent` 内容类型、punch 直连——全部已存在。
- **建议走"补丁移植进 MiniRTC"（路线 B），不要链接 `streamer.dll`（路线 A）**：`streamer.dll` 闭源且捆绑 UU 后端（WSS 信令、房间 token、`GeoIpContext`、`RemoteGuardContext`），与 GPL-3.0-only 的 CrossDesk 存在分发兼容风险，且单例句柄 ABI 无 PDB、随版本漂移。
- **差距收敛为 4 个传输点 + 1 个首帧点**（按对感知延迟/清晰度的影响排序）：① **同步点契约**（`is_keyframe` 只认 IDR，无法接受 intra-refresh/LTR 恢复帧）；② **丢包恢复尾延迟**（`hard_deadline ≥ 350 ms` + 等 IDR 回传 ~0.1-0.3 s，两段相加构成一次丢包的端到端代价）；③ **关键帧尖峰**（`key_frame_interval_=3000` 全靠按需 IDR）；④ **GoogCC 突发感知**（`link_pressure_detector`/`aimd_burst_size_control` 缺失）；⑤ 首帧加速。
- **传输之外的体验残差**（端侧工程，与传输线可并行）：采集→编码零拷贝链路核对、硬件光标、虚拟显示 DPI 档位、GPU 型号策略表；**手柄输入走 ViGEmBus 用户态客户端**——GameViewer 发布包自带 `bin/drivers/ViGEmBus/{sys,inf,cat}`，证明其手柄模拟用的正是与 Sunshine 相同的开源 ViGEmBus 驱动，无需自研 `uuycinput.sys` 类内核驱动即可达标。音频明确不做。

## 2. 证据对照表（MiniRTC 现状 vs GameViewer）

| 能力 | GameViewer 证据（streamer.dll 内嵌路径/参数） | MiniRTC 现状（crossdesk 源码路径） | 差距 |
| --- | --- | --- | --- |
| KCP 控制/数据通道 | `media/sctp/dckcp_transport.cc`、`dckcp_fec_generator/receiver.cc`、`kcp mss=`、`mix_kcp`、`kcp_sn_bitmask` | `src/transport/channel/data_channel_send.h:59`（`ikcpcb* kcp_`）、`SendReliableData` | 基本对齐；MiniRTC 走 RTP 封装 KCP，GameViewer 走 SCTP-over-KCP 混合 |
| QUIC DataChannel | `pc/quic_data_channel.cc`、`quic_client_connection.cc`、`quic_enabled=` | 无 | 可选，后置 |
| GoogCC 拥塞控制 | `goog_cc/`：`link_pressure_detector.cc`、`pearson_pressure_channel.cc`、`aimd_burst_size_control.cc`、`burst_group_tracker.cc`、`loss_observation_band.cc`、`unified_aimd_rate_control.cc` | `src/qos/`：`delay_based_bwe.cc`、`trendline_estimator.cc`、`loss_based_bwe_v2.cc`、`probe_controller.cc`、`alr_detector.cc`、`inter_arrival_delta.cc`、`aimd_rate_control.cc` | 缺突发/压力子模块（见 §4.3 S5） |
| RS-FEC 发送 | `rtp_rtcp/source/rsfec_sender.cc`、`rsfec_receiver.cc`、`fec_debt_bytes`、`fec_refunded_bytes`、`fec_reservations`、`fec_suppress_video_ratio`、`fec_suppress_window_ms` | `src/fec/fec_encoder.cpp`（OpenFEC `rs_small`）、`fec_adaptation_controller.h`（`FecDecision::kHealthy/kLoss/kCongested`）、**`src/transport/paced_sender/paced_sender.h:83-141` 已有 FEC 双预算 + 150 ms 老化** | **已对齐**（详见 §4.3 撤销说明）；残差：抑制触发源为 RTCP 丢包率而非 pacer overuse |
| RTX 重传预算 | `rtx_reservations`、`rtx_forced/early/late_admitted_bytes`、`rtx_rejected_keyframe_bytes` | `src/transport/rtx_ssrc_mapping.h`、`qos/nack_requester.cc`、`paced_sender.h` 的 `rtx_admission_budget_`/`rtx_send_budget_`/`deferred_rtx_`/`RtxDropStats`（10 类原因） | **已对齐** |
| 丢包恢复时限 | playout-delay RTP 扩展 + `render_delay_ms`（另一套机制） | 接收端**无 jitter buffer**；`src/qos/video_recovery_timing.h:38-57` soft/hard 截止 + `rtp_video_receiver.cpp:1296-1356` 超时放弃并等 IDR | **机制不同**：MiniRTC 的等效延迟源是帧装配队头阻塞，见 §4.2 S2 |
| 帧同步点判定 | `WebRTC-SpsPpsIdrIsH264Keyframe` field-trial + `frame_type=`/`idr_pic_id is invalid`/`nal_type < 32` 断言 + LTR `feedback_type`/`uiIdrPicId` marking/recovery（第四轮复核：`frame_is_keyframe`、RFI 均 0 命中，原引用作废；第五轮补认：其"非 IDR 同步点可解除等待"这一行为**无法**从字符串层证明，MiniRTC 的契约须自定，不是移植） | `rtp_video_receiver.cpp:40-60` `IsH264KeyFrame()` **仅认 NAL type 5**；`:1344` 放弃后置 `awaiting_keyframe_`，`:1259-1268` 丢弃其后所有完整 delta，`:1269-1271` 只接受 IDR 解除 | **契约过窄**：intra-refresh / LTR 恢复帧无法解除等待，见 §4.2 S1（S1-B 为自定契约） |
| OpenH264 LTR | 魔改 wels：`WelsBuildRefListScreen`、`bIsSceneLTR`、`ENCODER_OPTION_LTR`、`iLtrMarkPeriod`、`Receive LTR marking feedback / recovery request` | `src/media/video/encode/openh264/openh264_encoder.h:65`（仅 `ForceIdr()`、`key_frame_interval_=3000`） | **缺失且成本高**：上游 wels 在 `SCREEN_CONTENT_REAL_TIME` 下强制关 LTR，需 fork（见 §4.2 S3） |
| NvEnc D3D11 编码 | `encoder::NvEncD3D11Encoder`、`SetProcessGPUSchedulingPriority` | `src/media/video/encode/nvcodec/nvidia_video_encoder.h:139`（`NvEncoderD3D11*`）、`MiniRtcNativeVideoFrameD3D11Nv12=5` | 对齐；GPU 调度优先级可补 |
| NvEnc intra-refresh / LTR | **无 intra-refresh 证据**（`enable_intra_refresh`/`intra_refresh`/`intraRefresh` 全 0 命中，第四轮复核）；NVENC 侧仅 `NvOptimusEnablement`/`GetHwSchStatus`，`enableLTR`/`NvEncLTR` 亦 0 命中（第五轮）——硬件路径**无任何渐变恢复手段**，只有按需 IDR（`ForceIntraFrame` 1、`IDR_INTERVAL` 3、`uiIntraPeriod` 9）；LTR 只在 wels 软件分支 | `src/media/nvcodec/NvEncoderCLIOptions.h:696-706/742-746/837-844` 暴露 `enableLTR`/`enableIntraRefresh`/`intraRefreshPeriod`/`intraRefreshCnt` | **能力在、未接线**；S3 选 intra-refresh 是依据 MiniRTC 现成旋钮的等效实现，非移植 GameViewer 做法（见 §4.2 S3 归因说明） |
| QSV / AMF / oneVPL | `QSVD3D11Encoder`、`AMFD3D11Encoder`、`OneVplD3D11VideoDecoder` | `encode/wmf`（Media Foundation ≈ AMF 等价）、无 oneVPL | 低优先（Intel 机器覆盖） |
| D3D11/NVDEC 解码纹理 | `decoder::D3D11H264/H265Decoder`、`D3D11NvDecVideoDecoder`（`CopyCudaResToPlanarTexture`）、`D3D11FrameQueue`、`AmfD3D11CopyTexturePool` | `decode/wmf/d3d11_video_decoder.h`、`decode/nvcodec/nvidia_video_decoder.h`（`CUdevice`）、`D3D11DecodedNv12=6` | 对齐 |
| 关键帧去抖 | `not requesting refresh frame because of recently incoming frame / idle repeat` | `MiniRtcRequestVideoKeyFrame`（头文件注释"callers must rate-limit"）、`qos/video_recovery_timing.h:42-49` `SoftFirConfirmationDelayMs` | 去抖在应用层，可下沉 |
| 虚拟显示 | 自研 `GameViewerIddDriver.sys`、`super_screen` ini（2560x1600/DPI） | `apps/desktop/src/platform/windows/virtual_display/usbmmidd_*`（IddSampleDriver） | 功能等价，驱动不同 |
| 内核输入/音频 | `uuycinput.sys`（multi_mouse/pen）、`nevaudio.sys`、**`bin/drivers/ViGEmBus/ViGEmBus.sys`**（游戏手柄） | `platform/windows/input/windows_input_injector.cpp`（`SendInput`/`SendInputOnUserDesktop`），无手柄 | 键鼠 SendInput 够用；**手柄缺 XInput 虚拟设备 → 引入 ViGEmBus（同 Sunshine）**；音频不做 |
| 首帧加速 | `NativeUdpPreflightService::ExecutePreflight`、`wrapping_async_dns_resolver`、`StreamerCodecDetector.exe` + `config/streamer/*_capability_cache.json` | `src/ice/punch_*`、`signal_server_address.h`；无 preflight/能力缓存 | **缺失**：连接建立与 codec 协商耗时 |
| 编解码策略引擎 | `streamer-config.json`（按显卡正则禁用 H265、按机型限解码） | `web_video_limits.cpp`、`resolution_adapter/` | 部分对齐；缺远端硬件黑名单下发 |

## 3. 为什么不走"直接链接 streamer.dll"

已用 Ghidra（`-noanalysis` 导入 + `DecompileAt a2a6f0 a2a780`）+ capstone 双重验证的 ABI：

```c
void* ExchangeControlledInterface(const void* cfg /* rcx, 0x88 B */);  // ord2, RVA 0xa2a780
void* ExchangeControllerInterface(const void* cfg /* rcx, 0x90 B */);  // ord3, RVA 0xa2a6f0
// 返回进程级全局单例句柄（RVA 0x12e5dd0 / 0x12e5e90，field0 = .text 函数表 0xa2d880 / 0xa2ce20）
// 工厂内部 FUN_180d16c90/d162d0：config 逐 qword 拷贝 -> 0x110 B 会话对象 ->
//   [obj+0x100] 实现指针、[obj+0x108] shared_ptr 原子计数；空实现打日志(行号 37/39)
```

否决理由：

1. **许可**：CrossDesk 为 GPL-3.0-only（`xmake.lua:3`），MiniRTC 为 LGPL-3.0；`streamer.dll` 闭源 EULA，链接进 GPL 二进制有分发冲突风险。
2. **后端捆绑**：`signal::ControllerSignalConnection::Login()`、`GeoIpContext`、`RemoteGuardContext`、http `HttpRequest` 都在 dll 内部连 UU 服务器，无法离线复用视频管线。
3. **ABI 脆弱**：无 PDB 发布，单例句柄语义（重复调用覆盖 config）+ 手工函数表槽位靠逆推，随 GameViewer 升级漂移。
4. **体积**：20 MB 静态 libwebrtc 全家桶与 MiniRTC 的"轻量"定位（自研 `src/` 约 5k 行量级）不符。

路线 A 唯一场景：需要与 UU 云设备**互操作**（连同一房间）时才考虑。

## 4. 优先级与实施路线

### 4.0 三条主线与批次总览

传输改动只进 `deps/submodules/minirtc`（独立仓库 `kunkundi/minirtc`，LGPL，可上游），crossdesk 主仓跟进 `MiniRtcParams`/回调扩展与端侧模块；每阶段独立可验证、可回退。**音频不做**；输入维持 `SendInput`，仅手柄走 ViGEmBus 用户态客户端（同 Sunshine）。

| 批次 | 阶段 | 主题 | 周期 | 前置 | 交付目标 |
| --- | --- | --- | --- | --- | --- |
| **P0** | S0 | 尺子与参数化 | 3-5 天 | — | 分段 P50/P95 基线 + 全部延迟常量可配 |
| **P0** | E1 | 采集→编码零拷贝核对 | 0.5-1 周 | 与 S0 并行 | `capture→encode_submit` ↓ |
| **P1** | S1 | 帧同步点契约 | 1 周 | S0 | 非 IDR 恢复帧可解除等待 |
| **P1** | S2 | 丢包恢复尾延迟 | 1-2 周 | S1 | 等放弃段 P95 ≤ 200 ms、弱网 IDR ≤ 1/s（端到端 300 ms 由 S3 收口） |
| **P1** | S3 | 关键帧尖峰治理 | 1-3 天 spike + 1.5-2 周 | S1 | 卡顿 P95 ≤ 300 ms、IDR 尖峰 ↓50%、码率方差 ≤S1 末期 60% |
| **P2** | S4 | 屏幕内容编码调参 | 数天 | S0 | 文本清晰度持平、码率 ↓ |
| **P2** | S5 | GoogCC 突发感知 | 2-3 周 | S0 | 弱网分辨率保持率 ↑ |
| **P3** | E2 | 硬件光标 | ≤1 周 | — | 光标跟手、无撕裂 |
| **P3** | E4 | ViGEmBus 手柄 | 1-2 周 | — | XInput 游戏识别虚拟手柄 |
| **P3** | E3 | 虚拟显示 DPI 档位 | ≤1 周 | — | 对齐 GameViewer 档位矩阵 |
| **P3** | E6 | 安卓叠加层 UI | 1-2 周 | — | 工具栏/悬浮键语义对齐 |
| **P3** | S6/E5 | 首帧加速 + GPU 策略表 | 1.5-2.5 周 | S0 | 首帧时间 ↓、H265 误用 ↓ |
| **P4** | S7 | 资源占用与挂机负载 | 1-1.5 周 | S0 | 被控端 CPU/显存占用 ↓、软解不 OOM |

**排序依据**

- **P0 不可跳过**：S0 之前没有延迟类可调参数（`minirtc.h:528-609` 的 `MiniRtcParams` 只有 codec/hw/turn/degradation/content_type/frame_rate/bitrate），任何 A/B 都要改码重编，等于盲试。
- **P1 内部严格串行**：S1 是 S2 和 S3 的共同前置。S2 要压缩"放弃等待"，S3 要引入"非 IDR 恢复帧"——两者都直接改写 S1 定义的那条契约。若按旧方案先做 S2 再做 S3，S2 验收通过的东西会被 S3 推翻一次。
- **P2 与 P1 可交叠**：S4 是纯参数、S5 是纯新增模块，都只依赖 S0 的尺子，不依赖契约改动，可由另一人或插空做。
- **P3 完全独立**：E 线不进 minirtc，不受上游合入节奏影响，从第 1 周即可并行；批次内顺序可按人力互换（推荐 E2→E4→E3→E6，理由见各节）。
- **P4 是运营成本轨，不抢延迟主线档期**：S7 服务"长时间挂机 / 低配控制端"，只改策略阈值与线程、内存参数，不与 S1-S3 的契约耦合；排在 S0 之后，P1 期间由第二人力插空做。

### 4.1 P0 地基

#### S0 尺子与参数化（3-5 天，一切 A/B 的前提）

- 发送侧补 `capture → encode_submit → encode_done → pacer_exit` 三段打点，复用 `apps/desktop/src/gui/rendering/video_latency.h` 的 `VideoLatencyStats` 直方图结构（接收/渲染侧 `received→accepted→committed→gpu_completed→presented` 五段 + `pending_at_commit`/`drawable_wait_ms` 已存在，`ice_transport_controller.cpp:1646-1671` 已有 `delay_avg_ms/delay_p95_ms/encode_queue_drop_percent/pacer_reject_percent` 聚合——不是从零建）。
- **把硬编码常量搬进 `MiniRtcParams`/INI**，至少六组：
  - 装配截止：`soft` 系数 `(2, +30)` 与 `clamp(…, 100, 500)`、`hard` 系数 `(5, +80)` 与 `clamp(…, 350, 1000)`（`src/qos/video_recovery_timing.h:38-57`）、`kMaxFrameAssemblyMs=1500`（`rtp_video_receiver.cpp:38`）；
  - 同步点策略：是否接受非 IDR 恢复帧、刷新周期（S1 引入）；
  - pacer：`SetSendBurstInterval(relay ? 5 : 40)`（`ice_transport_controller.cpp:202-203`，重复于 `:2603-2604`）、`kDesktopPacerQueueLimitMs=100`（`:36`）、关键帧抢占（`paced_sender.cpp:12-24` 已设 `keyframe_flushing=true`）；
  - 编码：`key_frame_interval_=3000`、`iMinQp/iMaxQp`、AQ/complexity（`openh264_encoder.cpp:86-131`）；
  - NACK 重试表长度（S2 引入）；
  - 解码积压 `kMaxDecodeBacklog=2`（`ice_transport_controller.cpp:45`）。
- 顺带验证免费猜想：直连 burst 40→5-10 ms，看 `delay_p95_ms` 与 IDR 大帧能否单帧发完。注意此参数不影响总发送时间，只改变排队形状，主要收益在**缩短与关键帧抢占并发的排队延迟**。
- 口径：P50/P95 分段表 + 弱网（`netem` 100 ms/2%/抖动）三件套（见 §5），作为后续每阶段的唯一对照。
- **落地状态（S0-A 参数化，已完成）**：新增 `src/api/transport_tuning.h` 的 `minirtc::TransportTuning`（起始七字段，全 0 = 保留内置启发式；S2 追加 `adaptive_recovery_retries`、S1-B1 追加 `recovery_epoch_extension` 后共**九字段**），经 `MiniRtcParams.transport_tuning` → `PeerConnectionParams` → `ConnectionInfo` → `IceTransport::SetLocalCapabilities` → `IceTransportController` → `VideoChannelReceive`/`RtpVideoReceiver` 全链路下发；`NackRequester::SetMaxRetries` 单独下发。同时支持 `[transport]` INI 段同名键与桌面端 `CROSSDESK_TRANSPORT_*` 环境变量（`ConfigCenter::ApplyTransportTuning`，不持久化）。已接入的旋钮：`keyframe_interval_frames`、`nack_max_retries`、`frame_assembly_timeout_ms`、`soft_recovery_deadline_ms`、`hard_recovery_deadline_ms`、`pacer_burst_interval_ms`、`pacer_queue_time_limit_ms`、`adaptive_recovery_retries`、`recovery_epoch_extension`。soft/hard 在应用处强制 `hard >= soft`；默认值路径与改动前逐字节等价，可安全合入。
- **落地状态（S0-B 发送侧尺子，已完成）**：`VideoChannelSend::OnSentRtpPacket`（pacer 真正发出之后）按帧采样一次 `now - capture_time`，10 s 窗口输出 `Send egress frame age: channel=… avg_ms=… p95_ms=… samples=…`（`LOG_INFO`，Release 版可见，不依赖 `SPDLOG_ACTIVE_LEVEL<=DEBUG`）。选这个断点的理由：它是整条发送链唯一"一次覆盖全部阶段"的位置——采集拷贝、编码排队、编码服务时间、pacer 等待全在里面；每帧只取一个样本，避免关键帧尾部包把分布拖偏；负值或 >3 s 按时钟跳变丢弃。它与接收侧 `video_latency.h` 的 `received→presented` 相减，即可把"我们自己的排队"与"网络+对端渲染"分开，是 S1/S2 对照的主指标。
- **落地状态（S0-C 解码段尺子，已完成）**：GUI 的 `received→presented` 起点在解码之后，解码侧成本此前不可见。新增 `src/transport/decode_latency_meter.h` 的 `DecodeLatencyMeter`（5 s 滑窗、P95、内部互斥——异步解码器的回调可能来自解码线程）；`IceTransportController` 在 `codec->Decode` 提交前取 `decode_submit_us`，解码回调里算 `pipeline_us = decoded_at - submit`，写入所在 `StreamContext::decode_latency`，5 s 节流输出 `Decode pipeline: channel=… avg_ms=… p95_ms=… samples=…`（提交 `d8dc2aa`/`a8a800c2`）。它把"解码+解码器投递"与"GUI 渲染"接缝补齐：解码排队（`kMaxDecodeBacklog=2` 的等待）、解码服务时间、解码线程→回调的投递全部落在这一段。同步解码器（OpenH264/WMF 软解）该值≈单次 Decode 调用本身；异步解码器（D3D11 硬解）额外含投递线程延迟。对照口径：`Decode pipeline` ≈ `received 段之前`，GUI `received→presented` 是纯渲染侧，两者相加≈端到端接收侧延迟。

#### E1 采集→编码 D3D11 零拷贝链路核对（0.5-1 周，先审计后改）

- 现状：MiniRTC 输入侧已有 `MiniRtcNativeVideoFrameD3D11Nv12=5`（`ID3D11Texture2D` + `IDXGIResource::GetSharedHandle`），GameViewer 用 `[DxgiExternalFrame] adopt shared texture` 同类路径。
- 核对 `apps/desktop/src/screen_capturer/captured_nv12_frame.*` 与 `platform/windows/screen_capturer/screen_capturer_dxgi.cpp`：DXGI duplication `AcquireNextFrame` 产出的 texture 是否直接以 shared handle 交给 `NvEncoderD3D11`，中途有没有 CPU NV12 落地（`copy_to_nv12`）。
- 若有落地：补 D3D11 纹理直通（`MiniRtcSendVideoFrame` 的 native descriptor），省 1080p60 每帧 3-8 ms memcpy 与一次内存带宽争用。
- 同批顺手项（见 S7）：`nvcodec` 初始化后调 NVAPI `SetProcessGPUSchedulingPriority` + exe manifest 补 `NvOptimusEnablement`/`AmdPowerXpressRequestHighPerformance` 全局，防笔记本集显饿死编码队列。
- 与 S0 的耦合：E1 的验收正好是 S0 里 `capture→encode_submit` 那一段，所以两者并行做最省事。
- **落地状态（E1 审计完成，2026-12-04）**：结论比预期好一半、差一半。
  - **零拷贝链路已经存在且能用**：`apps/desktop/src/platform/windows/screen_capturer/dxgi_nv12_frames.cpp:87-90` 把 DXGI duplication 的桌面纹理直接包成 `MiniRtcNativeVideoFrameD3D11Nv12`（`texture_` + shared handle），minirtc 侧 `src/media/nvcodec/nv_encoder_d3d11.cpp:98-118` 走 `OpenShared()` → `RegisterResource(NV_ENC_INPUT_RESOURCE_TYPE_DIRECTX)` 直接喂 NVENC，只在首次打 `NVENC consuming shared DXGI NV12 textures directly`。这一段无需改动。
  - **但只有"不画光标"的帧才走它**：`screen_capturer_dxgi.cpp:703-707` 的条件是 `!cursor.draw && gpu_frames_ && (!intel_demand_ || intel_demand_->TryNative())`。`FrameCursor::draw`（`:50-53`）在"显示光标 + 光标不在采集纹理里 + 指针在本屏"时为真——**远程控制恰恰是这个场景的常态**，所以默认路径是 CPU 中转：`QueueReadback` 把桌面纹理 `CopyResource` 到 STAGING（`:400-410`）→ `Map`（`:422`）→ `libyuv::ARGBToNV12` 整帧 CPU 色彩转换（`:486-489`）→ `CapturedNv12FramePool::CopyFrom` 再整帧 `memcpy` 一次（`apps/desktop/src/screen_capturer/captured_nv12_frame.cpp:80-81`）→ NVENC `Upload()` 把 CPU NV12 传回 D3D11 纹理（`nv_encoder_d3d11.cpp:127-150`）。
  - 每帧代价：一次 `CopyResource`（GPU，便宜）+ Map 往返（`:422` 用 `D3D11_MAP_FLAG_DO_NOT_WAIT`，读不到就下一轮，稳态约 0.3-1 ms）+ `ARGBToNV12`（1080p **实测**单线程 0.34 ms / 4 线程 0.21 ms，见 §7 第十五轮——原来的"2-4 ms"估计被推翻，它不是本段主要成本）+ 3.1 MB memcpy（约 0.4-0.6 ms）+ 上传纹理（约 1-2 ms）。折算到 60 fps 是 4-8 ms/帧，占 16.6 ms 预算的 25-45%。
  - **修复按性价比排序**（均未实施，待 S0 尺子出基线后再动手）：①GPU 侧合成光标（像素着色器把光标贴进 NV12 纹理），把 `draw` 从"降级条件"里彻底移除——收益最大，改动在采集器内部、不碰 minirtc 接口；②去掉 `captured_nv12_frame.cpp:81` 那次多余 memcpy（`nv12_frame_` 已经在 CPU，pool 只是为了生命周期，可改成引用计数/双缓冲）；③`ARGBToNV12` 移到编码任务或分块多线程，降 capture 线程占用；④`intel_demand_` 的 CPU 偏好（`:663` `PrefersCpu()`）要单独核实是否仍在需要，Intel 机型上它会把本来能走 GPU 的帧也拽回 CPU。
  - 加上 S0-B 的 `Send egress frame age`，这四条改动的前后差别可以直接在同一把尺子上读出来（该指标天然包含采集侧拷贝、Map、转换与上传）。
  - **落地状态（E1-b，2026-12-04 已实施并提交）**：第 ② 项"多余 memcpy"已消除。做法是给 `CapturedNv12FramePool` 增加 `Acquire(width, height)`（复用原有空闲缓冲回收逻辑，只 `resize` 不做拷贝），并让 `ScreenCapturerDxgi::ConvertFrame()` 直接 `libyuv::ARGBToNV12` 写进池化帧的存储里（新增 `CapturedNv12Frame::MutablePixels()` / `PixelBytes()`）；两个调用点（`drain_readback`、`deliver_cached`）改为把产出的帧直接交给 `cached_cpu`，`CopyFrom` 退化为 `Acquire + memcpy` 仅供其它调用者。原先 `nv12_frame_` 这块 scratch 只在与池同时失败时兜底，正常路径不再产生第二份 3.1 MB 拷贝。编译通过（`crossdesk` 47.6s），静态核对：帧引用从 `Acquire` 的 1 起算，`cached_cpu.reset()` 触发 `Release()`，失败分支显式释放，无泄漏或双释放。**未验证**：没有跑过实机采集（`Send egress frame age` 的前后对比需要真实会话），收益按审计估算约 0.4-0.6 ms/帧。已补可运行用例：`apps/desktop/tests/captured_nv12_frame_pool_test.cpp`（target `captured_nv12_frame_pool_test`，33 条断言覆盖描述符平面指针/stride、奇数与零尺寸拒绝、短源缓冲拒绝、`max_cached_buffers=1` 时缓冲指针复用、`copy_to_nv12` 往返与短目标拒绝、`retain`/`release` 配平），`xmake -y -j 12 captured_nv12_frame_pool_test` → `all 33 checks passed`；D3D 转换段（`ConvertFrame` 的 Map/ARGBRotate/ARGBToNV12）仍需实机验证。
  - 剩余三项（GPU 光标合成、`ARGBToNV12` 多线程、`intel_demand_` CPU 偏好核实）未动。
  - **落地状态（E1-c 像素层与合成渲染器，2026-12-04）**：`cursor_bitmap_renderer.h/.cpp` 用 GDI `DrawIconEx` 把光标画进 top-down 32bpp DIB 并作为 BGRA 上传；单色光标在 `DI_NORMAL` 下整幅 alpha 为 0，改以 `DI_MASK` 反转出透明度。`cursor_composite_renderer.h/.cpp` 用 D3D11 全屏三角 + 光标纹理采样 + `SRC_ALPHA/INV_SRC_ALPHA` 混合把光标画进渲染目标，按 `plan.dest` 设 scissor/viewport，绘制前后恢复 RTV/rasterizer/scissor/viewport/blend。**已接入采集路径但默认关闭**：`DxgiNv12Frames::Init()` 为 `source_` 建渲染目标视图并初始化渲染器；`Convert(texture, plan, bitmap)` 在 `CopyResource` 之后、`VideoProcessorBlt` 之前完成合成；`ScreenCapturerDxgi` 在 `CROSSDESK_GPU_CURSOR=1` 时对"光标可见"的帧改走该路径，不再强制 CPU 回读。未开启时行为与之前一致。已知局限：光标移动时仍需 CPU 回读（没有保留"干净桌面纹理"以只重合成光标），HDR/旋转未适配，合成失败只丢光标、不丢帧。
  - **落地状态（E1-c 第 ③ 项：`ARGBToNV12` 并行化，2026-12-04）**：整帧色彩转换从单线程改为按偶数行分带并行——`apps/desktop/src/screen_capturer/nv12_convert.h/.cpp` 的 `ConvertBgraToNv12Parallel()` 把画面切成最多 `min(hardware-1, 4)` 条、每条不少于 64 行的带（切点落在偶数行上，保证 NV12 的交错色度平面不被拆坏），`Nv12ConvertThreadCount()` 保守地留一个核给采集与编码；`ScreenCapturerDxgi::ConvertFrame()` 里原来的 `libyuv::ARGBToNV12` 直接调用改走它。用例 `apps/desktop/tests/nv12_convert_test.cpp`（21 条断言）把并行结果与单线程参考逐字节比较，覆盖 512 行多带、行数不被带数整除、宽度不足一条带、stride 大于宽度、奇数高与空指针拒绝、线程数落在 1..4。`xmake -y -j 12 nv12_convert_test` → `all 21 checks passed`；`crossdesk` 构建 ok。**未验证**：每帧起线程的开销（4 线程 × 60 fps）与内存带宽上限下的实际收益，仍需实机用 `Send egress frame age` 对比。
  - **落地状态（E1 采集段分段计时，2026-12-04）**：既然实测把热点指向"回读 + 上传"，采集器自己也该有尺子。`ScreenCapturerDxgi` 现在在 5 s 窗口里累计并打印 `DXGI capture path: gpu_frames=… cpu_frames=… gpu_percent=… convert_avg_us=… rotate_avg_us=… cursor_avg_us=… nv12_avg_us=… map_miss_percent=…`——`convert_avg_us` 是整段 `ConvertFrame`，后三项分别是 `ARGBRotate`、CPU 光标合成、BGRA→NV12 的净耗时，`map_miss_percent` 是 `Map` 返回"仍在绘制"的比例（回读等待的直接度量）。这样"回读与上传是主要成本"这一条就能在同一行日志里被证伪或被证实，而不是继续靠推断。上传段（`NvEncoderD3D11::Upload`）不在采集器内，需要时用 S0-B 的发送侧帧龄相减得到。
  - **构建口径（会改变结论的适用范围，2026-12-04 实测）**：默认 `xmake f` 下 `USE_CUDA=false`（`apps/desktop/xmake/options.lua:13`），`minirtc` 目标**不编译** `src/media/nvcodec/*.cpp`（`deps/submodules/minirtc/xmake.lua:299-308`），于是本机默认构建走 `WmfVideoEncoder`（`video_encoder_factory.cpp:68`），而 CI 的 Windows/macOS 发布构建显式带 `--USE_CUDA=true`（`.github/workflows/build-windows.yml:120`、`build.yml:493`）。这一条同时意味着：E1 的零拷贝链路（`nv_encoder_d3d11.cpp`）与 S3 的全部 NVENC 结论**只在发布口径（USE_CUDA=1）成立**；本机若要复现，需 `xmake f --USE_CUDA=true`，否则只能编 spike target（它就是显式 `add_files` 了这几个源）。
  - **落地状态（上传段计时，2026-12-04）**：`NvEncoderD3D11::Upload` 每帧给 `UpdateSubresource` 计时，5 s 打一行 `NVENC upload: avg_us=… samples=…`，把"回读 + 上传"里最后一段没量过的补上。它只在 `USE_CUDA=1` 的构建里存在——本机验证走 `minirtc_nvenc_intra_refresh_spike`（该 target 显式编译这几个源），`build ok` 2.1 s。
   - **落地状态（E1-c 几何层，2026-12-04）**：第 ① 项的坐标层已抽出并可测——`apps/desktop/src/platform/windows/screen_capturer/cursor_composite_rect.h` 提供 `CursorImageMetrics()`（单色光标高度折半、热点读取）与 `PlanCursorComposite()`（虚拟屏幕坐标 → 纹理像素、热点平移、四边裁剪、越界返回不合成）。用例 `apps/desktop/tests/cursor_composite_rect_test.cpp`（32 条断言，覆盖负原点副屏、左右边缘裁剪、跨屏跳过、隐藏/空句柄、零尺寸纹理），`all 32 checks passed`。**着色器绘制与 D3D 资源管理未接**，仍需真机；HDR/旋转未适配。光标位图光栅化已抽出：`cursor_bitmap_renderer.h/.cpp` 用 GDI `DrawIconEx` 把光标画进 32-bpp BGRA（单色光标无 alpha，改用 `DI_MASK` 掩码恢复透明度），用例 `cursor_bitmap_renderer_test` 19 条断言（颜色序 BGRA、彩色光标不透明、单色掩码透明/不透明两侧、隐藏与零尺寸拒绝、按图标自身尺寸渲染）全部通过。
  - **落地状态（E1-c 光标-only 帧不再回读，2026-12-04）**：`deliver_cached` 遇到"桌面没变、只有光标动了"时，原先是把 `CleanDesktop()`（上一帧的干净桌面副本）整帧回读到 CPU 再合成光标。现在先试 GPU 重合成：`DxgiNv12Frames::Recomposite(plan, bitmap)` 复用 `source_` 里那份桌面副本，只重画光标并重新 `VideoProcessorBlt`，成功就 `publish` 并返回，一次 CPU 读回都不发生；失败（合成不可用、plan 越界、目标槽仍被异步消费者占用）才回落到原来的回读路径。为此把 `Convert` 拆成"取桌面副本 + `BltFromSource`"，两处共用同一段 slot/合成/Blt 逻辑，行为差异只有 `CopyResource` 那一步。
  - **落地状态（E1-c 默认启用，2026-12-04）**：`CROSSDESK_GPU_CURSOR` 语义反转——GPU 光标合成改为**默认开启**，构造时打一行 `DXGI: cursor compositing mode: gpu|cpu`；`CROSSDESK_GPU_CURSOR=0` 显式回落 CPU 路径，旋转/HDR 输出与 `Recomposite()` 失败仍按帧回落。`screen_capturer_dxgi.h` 注释同步。**未验证**：真实会话里光标形状/alpha 是否正确、`Send egress frame age` 的前后对比。
  - **落地状态（E1-c 的适用边界，2026-12-04）**：GPU 直通路径只在"未旋转 + SDR"时建起来——`screen_capturer_dxgi.cpp:339-346` 原本已排除旋转输出，本次补上 HDR 条件（`hdr_white_scale_ <= 0`）并打一行 `DXGI: HDR output, capture stays on the CPU path`。理由是旋转靠 CPU 的 `libyuv::ARGBRotate`、HDR 靠 `HdrToneMapper`，两者都只存在于回读路径，而 `DxgiNv12Frames` 对它们一无所知（全文件无 HDR 字样，色彩空间在 `Init()` 里写死为 SDR 的 RGB/YUV 组合）。HDR 开关切换时 `ReleaseDuplication()` 会重建采集，所以"从 SDR 切到 HDR"会自动落回 CPU 路径，不需要额外状态机。
  - `intel_demand_->PrefersCpu()` 核实结论：它不是 Intel 专用开关，而是 minirtc 的 CPU 消费者反馈通道（`DxgiNv12Frame::Readback` 会 `RequestCpuFrames()`，2 秒内回落到 CPU 路径），**应保留**，审计第 ④ 项结案。为免"保留"变成"不知道还在不在用"，采集器新增 `driver_cpu_requests_`，并随 `DXGI capture path` 打 `driver_cpu=`：非零说明这条回退仍在触发，长期为零则可安全删除。

### 4.2 P1 延迟主线（严格串行）

#### S1 帧同步点契约（1 周，S2/S3 的共同前置）

**为什么这是 P1 的第一项**：当前接收端只有一种"重新同步"的办法——等到一个完整的、NAL type 5 的 IDR（下列行号已对齐 2026-12 当前树）：

- `rtp_video_receiver.cpp:52` `IsH264KeyFrame()` 只检查 `(nal[0] & 0x1f) == 5`；
- `:1460-1462` 帧龄超 `FrameAssemblyTimeoutMs()`（默认 1500 ms）或 `recovery_age_ms > hard_deadline_ms` → `recovery_timed_out`；
- `:1508` 置 `awaiting_keyframe_ = true` 并立即 `SendKeyFrameRequest()`；
- `:1422-1431` 期间**主动丢弃**所有已完整 delta（注释：保留 IDR 头的修复机会）；
- `:1432-1433` 只有 `is_keyframe` 能解除等待（`awaiting_keyframe_ && is_keyframe` 才允许越过 `has_blocking_nacks`）；
- `:1451` 帧真正被放行时清 `awaiting_keyframe_` 并记录直方图样本。

这条契约本身是对的（宁可停也不喂断链的 P 帧），但它是 S3 的硬阻塞：**intra-refresh 与 LTR 恢复帧都是 P 帧**，永远拿不到 NAL 5。若直接上 S3 并把 `key_frame_interval_` 降到"纯兜底"，一次丢包会冻结到下一次周期性 IDR（3000 帧 ≈ 50 s @60fps）——这是必须提前拆掉的雷。

- 实施（按改动量递增，建议 A 先落地、B 随后）：
  - **A. 短 GOP 作同步锚（必做）**：`key_frame_interval_` 由 3000 帧改为 2-5 s 对应的帧数，使任何情况下冻结上界可控。代价是每个 GOP 一个中等尖峰，需 S3 一起摊薄。
    - **落地状态（2026-12-04，S1-A 已实现）**：新增持久化配置 `screen_keyframe_interval_s`（`Settings` 段；0 = 保持 3000 帧默认，非 0 钳到 **2-5 s**），`ConfigCenter::Load/Save` 读写、`SetScreenKeyframeIntervalSeconds()` 写盘；`ApplyTransportTuning()` 负责换算——`CROSSDESK_TRANSPORT_KEYFRAME_INTERVAL` 环境变量优先（便于 A/B），否则 `seconds × video_frame_rate`（会话尚未设帧率时按 60 兜底），并打一条 `Screen key-frame anchor: interval_frames=... source=config|environment` 便于现场核对。链路已核实：`MiniRtcParams.keyframe_interval_frames` → `minirtc_inner.cpp:79` → `PeerConnectionParams.transport_tuning` → `ice_transport_controller.cpp:115-117` `media_config_.key_frame_interval`。**局限**：编码器在建会话时读取该值，改配置需重连；`screen_keyframe_interval_s` 暂无设置界面入口，只能改 `config.ini`。
  - **B. 接受非 IDR 同步点（S3 的真正前置）**：新增"refresh 完成帧"判定——编码端把刷新周期/位置（intra-refresh 的 `intraRefreshPeriod/Cnt`，或 LTR 的 marking 序号）下发给接收端；**下发方式已定为 RTP 头扩展**（评审见本节"S1-B 线上信号方案评审"，SDP 属性与 SCTP 旁路均被否决），`:1432-1433` 的放行条件从 `is_keyframe` 泛化为 `is_keyframe || is_sync_point`。
  - **C. LTR marking 反馈（可选）**：`ENCODER_LTR_MARKING_FEEDBACK` 自带"可作恢复参考"语义，最优雅但依赖 S3 的编码侧改造，不单独做。
- 兼容性：**不涉及 SDP 与 `libs/wire` 版本协商**——同步点信号走 RTP 头扩展，未识别 id 的扩展对浏览器与旧对端都是忽略语义，Web 客户端 jitter buffer 行为不受影响；开关默认关闭时线上字节逐字节不变。
- 验收：注入单包丢失后，`awaiting_keyframe_` 持续时长直方图（新增打点）不再出现 >2 s 的样本（S1-A 短 GOP 保证上界）；端到端"恢复时长 P95 ≤ 500 ms"作为 P1 批次（S1+S2+S3）完成后的整体验收项，不在本节单独卡（S2 前 hard 下限 350 ms 使 500 ms 处于边界）。
- **落地状态（2026-12-04，直方图打点已就位）**：`RtpVideoReceiver` 新增 `awaiting_keyframe_` 持续时长直方图，三个进入点（`newer_complete_keyframe_available` 达超车、帧同步点超时放弃、`SendKeyFrameRequest(enter_awaiting_state=true)`）都记录起点，帧放行处记录时长并分桶 `<50 / <100 / <200 / <500 / <1s / <2s / <5s / >=5s`，每 10 s 打一行 `Awaiting keyframe: samples=… max_ms=… over_2s=… buckets[...]`。这是"放弃太晚（S2）"与"关键帧没来（S1/S3）"的分界指标，也是 S1/S2 阶段验收的数据来源；不涉及任何线上字节变化，旧对端行为逐字节不变。
- **S1-B 线上信号方案评审（2026-12-04，实现前的决策记录）**：要害是"接收端怎么知道这一帧是同步点"。三条候选与结论：
  - **方案 1：RTP 头扩展（选定）**。发送端在同步点帧的每个 RTP 包上携带一个 4 字节 `recovery_epoch`，接收端 depacketize 时把它挂到帧上；帧完整且 `epoch` 大于当前 resync 代次，就当作同步点放行。优点：零新增往返、与帧同路到达、丢包时随该帧一起被判定，语义最紧。代价是与现有 abs-send-time 的一字节扩展块**不能混用格式**（RTP 规定一个扩展块要么一字节要么两字节）：直连/局域网模式目前根本没有协商 abs-send-time（`video_channel_send.cpp:138-152` 的 id 来自 SDP），所以直连模式可直接用两字节格式 + 固定 id 32（0x20，避开 1-14 与 15 保留位）；web 模式若浏览器协商了 abs-send-time，则本端**不发**该扩展（浏览器也不需要，它靠自己的 NACK/关键帧逻辑）。**由此带来的能力边界要计入 S3 收益评估**：非 IDR 同步点的解锁只覆盖直连/局域网路径，web 客户端仍只能等周期 IDR——S3 的"消除关键帧尖峰"对浏览器路径无效，验收与收益估算都必须按路径分开写。
  - **方案 2：数据通道旁路信令（否决）**。每帧一条 SCTP 消息声明 epoch：不改进 RTP 解析，但 60 条/秒的额外消息与 RTP 走不同队列，信令先到会提前放行、后到会让放行迟一帧，且丢一条消息就失效——把一个"帧内可判定"的问题变成了"跨通道一致性"问题。
  - **方案 3：H.264 SEI recovery point（否决）**。零协议改动最诱人，但要求编码器主动发 SEI：OpenH264 在上游的 SCREEN_CONTENT_REAL_TIME 分支被强制关掉 LTR（见 S3），NVENC 不提供 recovery-point SEI 注入点；自己复习 SEI 与自建 RTP 扩展工作量相当，却多一层"解码器是否消费该 SEI"的不确定性。
  - **分两步落地**：S1-B1（1-2 天）扩展读写 + 直连模式开关 + 单测（epoch 比较、扩展缺失时行为不变）；S1-B2（2-3 天）把 epoch 接进 `:1269-1271` 的放行条件，与 S3 的刷新周期对齐。**验收铁律**：旧对端（不发该扩展）行为必须逐字节不变——与 S0 的参数化同一原则。
  - **落地状态（2026-12-04，S1-B1 已实现）**：接收侧 `RtpPacket::Parse` 新增两字节格式解析（profile `0x1000`，元素 `id/len/data` + 32 位对齐填充，与既有一字节分支并存），`RtpPacket::GetRecoveryEpoch()` 返回 id 32 的四字节值；H.264 帧的三个入口（单 NAL、FU-A 分片、填充包）都把 epoch 记到 `PendingFrame::recovery_epoch` 上——挂在帧而非包上，因为一帧的所有包必须同值，不一致是发送端 bug 而非可合并状态。发送侧 `RtpPacketizer::SetRecoveryEpoch()` 在 `SendVideo` 每个关键帧自增一次 epoch 并写入 `AppendRecoveryEpochExtension()`：12 字节两字节头扩展（profile 4 + 元素 6 + 填充 2），仅 H.264 打包器实现，且 `ShouldAppendRecoveryEpoch()` 保证与 abs-send-time 互斥。开关是第九个旋钮 `recovery_epoch_extension`（INI `[transport]` 与 `CROSSDESK_TRANSPORT_RECOVERY_EPOCH_EXTENSION`），默认 0 → X 位不置位、线上逐字节不变。
  **S1-B2 第一步（代次铺满全帧 + 切换打点）已完成**：发送侧对每一帧都调 `SetRecoveryEpoch(enabled, recovery_epoch_)`（代次仍只在关键帧自增），使 delta 能表明"我属于哪个 IDR"；接收侧在帧放行时比较代次，变化则打 `Recovery epoch N released (previous=…, keyframe=…, waited_ms=…)`。**放行判定仍只认 IDR**：代次目前只用于观测"新 IDR 是否真的到达"，不参与放行——放行需要确认该代次的 IDR 已进入解码器参考链，接收侧看不到解码器状态，贸然按代次放行会把缺 IDR 的 delta 喂给解码器。
  **用例覆盖（2026-12-04）**：`tests/rtp_packet/recovery_epoch_test.cpp` 增三条——一帧分片成多个 RTP 包时**每个包都带同一代次**（接收侧按帧存值，混帧会被判成发送端 bug）；连续两次 `SetRecoveryEpoch` 以最后一次为准；关闭后不再打扩展。加上原有 23 条共 26 条断言。

#### S2 丢包恢复尾延迟（1-2 周，收益最直接）

**先修正上一版的判断**：上一版曾建议"让完整的后续帧超车"。核对 `Process()` 全流程后该方案不成立，原因已写在 S1：放弃后接收端主动丢弃 delta，正是因为它们无法解码；超车的实际效果是把断链 P 帧喂给解码器（花屏直到下次刷新）、并让 `:1259-1268` 的防御逻辑永不生效、打乱 `:1345-1350` 的 `nack_->ClearUpTo()` 语义。**本版撤回该方案，不作为任何阶段的实施项。**

真实的尾延迟构成是两段相加：

| 段 | 量级 | 由什么决定 | 归属 |
| --- | --- | --- | --- |
| 等放弃 | 旧公式 `clamp(5*RTT+80, 350, 1000)`；S2 配对公式生效后为 150-600 ms（`HardFrameRecoveryDeadlineMsFromSchedule`，见下方落地状态） | `hard_deadline` | 本节 |
| 等 IDR 回来 | ~0.1-0.3 s（1080p 屏幕内容 IDR 约 100-300 KB，8 Mbps 链路上光传输即需此时长）+ 1 个 RTT | 按需 FIR + IDR 体积 | S3 摊薄、S1 缩短 |

注意 `soft_deadline`（`clamp(2*RTT+30, 100, 500)`）**不让任何帧出队**：`:1299-1312` 里它只做"升级 NACK 强度"与"soft+确认窗口后发 soft FIR"两件事。因此上一版 line 71 只调 soft 的公式拿不到 P95 收益——旋钮在 hard。

- **落地状态（2026-12-04，S2 第 1 条的第一层已实现）**：`src/qos/video_recovery_timing.h` 新增 `RecoveryRetryScheduleMs(rtt_ms, max_retries)` 与 `HardFrameRecoveryDeadlineMsFromSchedule(rtt_ms, max_retries, min_ms = 150, max_ms = 600)`——把"重试表总时长 + 1×RTT"直接算成硬截止，取代原来那条独立的经验直线。`RtpVideoReceiver::GetFrameRecoveryTiming()` 在**未显式给 `hard_recovery_deadline_ms`** 时，若 `nack_max_retries > 0` 就改用该函数（`rtp_video_receiver.cpp:908-918`），两个旋钮因此天生成对：改重试次数，截止时间自动跟着走。换算示例：RTT 100 ms + 3 次表 → `0x/1x/2x` 共 3×RTT，再留 1×RTT 返程 → 400 ms（旧公式 580 ms）；RTT 20 ms + 4 次表 → 120 ms 被下限提到 150 ms（旧 350 ms）。默认全 0 时逐字节保持旧行为。**已知取舍**：上限 600 ms 意味着 RTT 很高（如 500 ms）且重试表较长时，最后一次重试会落在截止之后而永不发出——这是有意选"少一次无效重试、少 400 ms 尾延迟"，不是遗漏。
- 实施：
  1. **hard 与 NACK 重试表成对下调**。`:52-55` 的注释说明 hard 的 `5×RTT` 正是照 `0x/1x/2x/4x` 重试表留出的"最后一次 RTX 返程"窗口，所以两者必须联动：重试表压到 `0x/1x/2x` 时，`hard = clamp(3*RTT + 40, 150, 600)`（RTT 40 ms → 160 ms；RTT 100 ms → 340 ms）。**单改 hard 不改重试表必然放大 IDR 率**（就是 §6 风险描述的风暴）。
  2. **按路径分段而非全局一刀切**：LAN/低 RTT 用 3 次表；高 RTT（>150 ms）或高丢包（>5%）路径保留 4 次表——`NackRetryRttMultiplier`（`:23-36`）已有 `has_rtt_sample` 分支，按同一套判据扩展即可。**已实现（2026-12-04）**：`TransportTuning::adaptive_recovery_retries` 打开后，`RtpVideoReceiver::UpdateAdaptiveRetryBudget()`（`rtp_video_receiver.cpp:965-985`）在每次 RTT 更新时判定：`rtt_ms > 150` 或接收端自算丢包率 `> 5%` → 4 次表，否则 3 次表；变化时经 `NackRequester::SetMaxRetries` 立刻生效并打一行 `Recovery retry budget: retries={} schedule={long|short} rtt_ms=… loss_percent=…`（只在切换时打，不会每秒刷）。丢包率取 `fraction_lost_`（Q8，由 `cumulative_loss_`/`extended_high_seq_num_` 算出，与 RTCP RR 同源），经新增的 `FractionLost()` 在 `receiver_stats_mtx_` 下取快照，锁序固定为 `nack_mtx_ → receiver_stats_mtx_`（全文件无反向持有）。硬截止随之使用"实际生效的"表长度，而不是配置里的名义值。默认关：`nack_max_retries` 仍是唯一权威。
  3. **软 FIR 前置保留**（`:1306-1312`）：它把第二段的起点提前一个确认窗口，是纯收益，不要动。
  4. hard 下限从 350 ms 下调后，必须复核"放弃时刻 ≥ 最后一次 RTX 预计返程"这一不变量，否则等于把延迟换 IDR。
- 验收（P1 整体验收在 S1+S2+S3 全部完成后；本节只验过程指标）：等放弃段（`awaiting_keyframe_` 置位时刻 - 丢包时刻）P95 ≤ 200 ms、弱网每秒 IDR ≤ 1 次；端到端"单次卡顿 P95 ≤ 300 ms"须待 S3 intra-refresh 摊薄第二段（等 IDR 0.1-0.3 s）后才成立，不在本节单独卡。

#### S3 关键帧尖峰治理：NVENC intra-refresh 先行（1-3 天 spike + 1.5-2 周，依赖 S1）

- **证据来源标注（第四轮）**：GameViewer 自身没有 NVENC intra-refresh 证据（`enable_intra_refresh`/`intra_refresh`/`intraRefresh` 在 `streamer.dll` 全 0 命中；其 LTR 只在软件分支（`WelsBuildRefListScreen`/`bIsSceneLTR`/`uLTRSentNum`，正是本文列为"暂缓"的路线），硬件路径没有任何渐变恢复手段（见下条第五轮补认）。本阶段选 intra-refresh 是 CrossDesk 基于 MiniRTC 现成旋钮（`NvEncoderCLIOptions.h:696-706/742-746/837-844` 已暴露 `enableIntraRefresh`/`intraRefreshPeriod`/`intraRefreshCnt`，而 NVENC 是远程控制主流编码路径）的**等效推导**，不是移植 GameViewer 做法。归因预案：若 S3 验收不达预期（intra-refresh 与 `ULTRA_LOW_LATENCY` 组合受限、刷新期码率抬升），应回到 GameViewer 实证过的 wels LTR 路线做对照实验，而不是怀疑"借鉴对象没做过"。
- **第五轮补认（无参考实现 → 加 spike gate）**：`enableLTR`/`enableIntraRefresh`/`NvEncLTR` 在 `streamer.dll` 全文 **0 命中**，而 `ForceIntraFrame` 1、`IDR_INTERVAL` 3、`uiIntraPeriod` 9 在场 —— GameViewer 的硬件路径**既无 LTR、也无 intra-refresh**，丢包恢复只有"按需 IDR + 动态改 IDR 周期"。结论有两面：① S3 要治的尖峰在对方硬件路径上同样存在且未解，需求成立；② S3 在本项目是**首创**而非补齐，不能按普通"接线"估工。**排期前先做 1-3 天 spike**：目标驱动 + `NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY` + H.264 单 slice，验证 `enableIntraRefresh` 是否真生效、刷新期瞬时码率抬升幅度、与 `MaintainResolution` 是否冲突。spike 不通过则**降级为"S1-A 短 GOP + 接受 IDR"并结案**，不要滑向 fork wels（3-4 周 + 自维护 xmake 构建）。

- **落地状态（2026-12-04，spike 已跑，门禁按"未通过"处理）**：新增 `deps/submodules/minirtc/tests/nvenc/intra_refresh_spike.cpp`（xmake target `minirtc_nvenc_intra_refresh_spike`，`set_default(false)`，不参与默认构建），并给生产封装加了只读钩子 `NvEncoder::GetLastIntraMbCount()`（`NvEncoder.cpp:520` 从 `NV_ENC_LOCK_BITSTREAM::intraMBCount` 取值，`getRCStats=1` 已在既有代码里）。本机 RTX 驱动、1080p60、CBR 8 Mbps、`NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY` 实测：

  | 变体 | init | IDR 帧 | 帧字节 median | `intraMBCount` 合计 |
  |---|---|---|---|---|
  | off | ok | 1 | 2688 | 649148 |
  | on, period=60, cnt=0 | ok | 1 | 2688 | 649148 |
  | on, period=60, cnt=136 | ok | 1 | 2688 | 650446 |
  | on, period=60, cnt=136, idrPeriod=60 | ok | 2 | 2713 | 655248 |

  - `NV_ENC_CAPS_SUPPORT_INTRA_REFRESH`：H.264 = 1、HEVC = 1；`enableIntraRefresh=1` 在该包络下**初始化成功**，说明旋钮存在且被接受。
  - `idrPeriod` 确实生效（短 GOP 变体出现 2 个 IDR），但 **三个 intra-refresh 变体与关闭组在帧字节与 intra MB 计数上无可区分差异**（差 <1%）——"被接受"不等于"被使用"。
  - `intraMBCount` 本身不可信：关闭组也报每帧 ~7600/8160 个 intra MB，与 2.7 KB 的帧长自相矛盾；怀疑 `NV_ENC_LOCK_BITSTREAM` 头文件版本与运行驱动 API 版本不匹配（结构尾部字段读到了无效内存）。
  - **第二次尝试（`nvEncGetEncodeStats`）也失败**：给 `NvEncoder` 加了 `bool GetEncodeStats(NV_ENC_STAT*)` 钩子并在每帧后查询，四个变体 90 帧**全部返回非 `NV_ENC_SUCCESS`**（`stats_ok=0`）。该 SDK 版本（`thirdparty/nvcodec/interface/nvEncodeAPI.h`，`NV_ENC_STAT_VER = NVENCAPI_STRUCT_VERSION(1)`）里没有 `enableStats` 之类的初始化开关，因此不是"少打开一个 flag"，而是本机驱动不接受这个查询。
  - **结论（解码侧，决定性）**：新增 `tests/nvenc/intra_refresh_decode_spike.cpp`（target `minirtc_nvenc_intra_refresh_decode_spike`）——NVENC 编 60 帧 → 整帧丢弃第 10 帧（模拟丢包）→ openh264 逐帧解码 → 与源 Y 平面比 PSNR：

    | 变体 | 丢包前 | 丢包后平均 | 最小 | 恢复帧数 |
    |---|---|---|---|---|
    | no_loss（harness 自检） | 49.6 dB | 49.6 dB | 49.5 dB | 1 |
    | ir=off, gop=3000 | 49.6 dB | **17.7 dB** | 16.1 dB | **未恢复** |
    | ir=on, period=20, gop=3000 | 49.6 dB | **17.7 dB** | 16.1 dB | **未恢复** |

    **ir=off 与 ir=on 的逐帧 PSNR 轨迹完全一致**（24.16 / 23.84 / 22.23 / … / 17.81，50 帧逐帧相同）——两份输出是同一份码流。这不是"效果不可观测"，而是 `enableIntraRefresh` **没有生效**。同时这也验证了 gop=3000 时"丢一帧、漂移到流结束"正是文档 §6 担心的"丢一次包冻 50 秒"。
  - **S3 定案：NVENC intra-refresh 在 MiniRTC 当前配置下不可用，门禁判未通过，不排实现。** 后续只有两条路：(a) 走 S1-A 短 GOP + 按需 IDR（已排期，兜底）；(b) 真要 intra-refresh 就得换注入点（如逐帧 `NV_ENC_PIC_FLAG_FORCEINTRA` 的局部刷新，或 fork wels），成本超出 P1。建议 (a)。
  - 附带产物：解码回放闭环（编码→丢帧→解码→PSNR）本身可复用，S1-B2 的验收（"丢包后多少帧恢复"）直接用它。
- 修正上一版：NVENC 侧 `enableLTR`/`enableIntraRefresh`/`intraRefreshPeriod`/`intraRefreshCnt` 在 `src/media/nvcodec/NvEncoderCLIOptions.h:696-706/742-746/837-844` 已暴露，且 NVENC 是远程控制主流路径 → **NVENC intra-refresh 是主路径**（滑动窗口刷新，无整帧 IDR 尖峰）。
- 实施：
  - `enableIntraRefresh=1` + `intraRefreshPeriod≈2*帧率`、`intraRefreshCnt≈周期/步长`；与 S1-B 的"同步点下发"配对，接收端据此认定刷新完成帧。
  - 保留 S1-A 的短 GOP 作为**兜底锚**，不追求"零 IDR"。
  - 目标：把单次丢包的第二段代价（等 IDR）从 0.1-0.3 s 压到 1 个刷新周期内、且不产生码率尖峰。
- **OpenH264 LTR 从"兜底路径"降级为"远期/不做"**：上游 openh264 在 `iUsageType == SCREEN_CONTENT_REAL_TIME && !bIsLosslessLink` 时强制把 `bEnableLongTermReference` 置 false（`codec/encoder/plus/src/welsEncoderExt.cpp` 的 `WelsEncoderApplyLTR` 路径上游前置判断；参见 chromium 的 [openh264 同步 diff](https://chromium.googlesource.com/external/github.com/cisco/openh264/+/147c9052b86a7c40d5d0ff32486e40e0742e0da4%5e%21#3)），而 MiniRTC 正是 `SCREEN_CONTENT_REAL_TIME`（`openh264_encoder.cpp:86-89`）。要做必须 fork wels（**GameViewer 的 `WelsBuildRefListScreen`/`bIsSceneLTR` 就是这条路的证据**），而 openh264 是 xmake 预编译包（`xmake.lua:103`，2.6.0），fork 意味着自维护构建。除非出现"必须支持软编低延迟"的明确需求，否则不做。
- 验收：弱网下 **on-demand IDR（FIR/PLI 触发）次数相对 S1 末期基线 ↓≥50%**（注意不是相对 S0：S1-A 短 GOP 使周期性 IDR 本身增加约 10×，尖峰总量对比 S0 会失真）、**码率方差（弱网 10 s 滑动窗口）≤ S1 末期 60%**、**"pacer 队列 > 100 ms"样本占比 ↓≥50%**；S2 的"每秒 IDR ≤1 次"约束不回归；P1 批次端到端目标（§5 三件套：卡顿 P95 ≤ 300 ms、恢复 P95 ≤ 500 ms）在此闭环。

### 4.3 P2 清晰度与带宽主线（与 P1 交叠，只依赖 S0）

清晰度 = 码率预算 × 编码效率 × 码率分配稳定性。三者分别由 S5（稳定性）、S4（效率）、E5（避免 H265 误用）覆盖。

#### S4 屏幕内容编码调参（数天，低成本高感知）

- 纯参数 A/B：`iMinQp=18`（`openh264_encoder.cpp:115`，文本场景 18 偏低，试 22-26 省码率换稳定清晰度）、屏幕内容主动关 AQ（`bEnableAdaptiveQuant=false`，`:98-99`，对齐上游 `SCREEN_CONTENT_REAL_TIME` 行为，需验证对文字锐度是否净损失）、`LOW/MEDIUM_COMPLEXITY` 切换（`:101-105`）、NVENC `enableAQ=single_pass?0:1` + `aqStrength=8`（`nvidia_video_encoder.cpp:182-185`）。
- 依赖 S0 的参数化入口与分段口径，否则只能改码重编盲试。
- **落地状态（S4 第一刀，2026-12-04）**：① 编码线程数按分辨率收敛——iMultipleThreadIdc 从 min(核数/2, 8) 改为 min(clamp(像素数/1.5M, 2, 4), 核数/2)（openh264_encoder.cpp:120-130），1080p 用 2 条、4K 用 4 条，不再按 32 核机给 8 线程（原实现把切片开销 × 帧率摊到每一帧）；② QP 范围旋钮化——新增第 10/11 旋钮 ncoder_min_qp/ncoder_max_qp（0 -> 内置 18/34，应用处 clamp 到 [10,51] 且 min<=max），链路 TransportTuning -> MediaCodecConfig.min_qp/max_qp -> OpenH264，INI 走 [transport] 段、环境变量 CROSSDESK_TRANSPORT_ENCODER_MIN_QP/_MAX_QP，生效时打 OpenH264 QP range: min=… max=…。AQ/复杂度/帧跳过维持已有条件逻辑（S4 其余两条已在此前实现）。**未验证**：QP 与线程数对文本锐度和单帧编码时延的实际影响需要真实会话对比（Send egress frame age + 主观清晰度）。

#### S7 资源占用与挂机负载（独立轨 P4，1-1.5 周，S0 后可插空）

> 位置说明：本节暂驻在 §4.3 之后，便于与其他 GameViewer 端侧证据对照；排期上属独立 **P4** 轨，不并入 P2 的清晰度主线（它只依赖 S0 的采样器）。

**真缺口（第三轮核实后修正；收益=挂机/CPU/显存占用下降）**

- **软解回退态的等价机制（事实成立，做法要改）**：GameViewer 的 `VideoDecoderSoftwareFallbackWrapper Configure max_render_resolution={}*{}`、`max_decoder_frame_memory_length`、`frame_size_pixels=` 在 MiniRTC 侧确实零命中（`src/` 全量 grep，第三轮复核；第五轮反向确认 `streamer.dll` 内 `max_decoder_frame_memory_length` ×3、`VideoDecoderSoftwareFallbackWrapper` ×1，该钳制在对方媒体栈内确实存在）。但"按渲染分辨率上限降档解码"在 Windows 落不了地：H264 软解回退是 `OpenH264Decoder`（`video_decoder_factory.cpp:140` 与 `:165` 都走 `CreateVideoDecoder(clock, false, …)`），wels 的 `DecodeFrameNoDelay` 没有 lowres 参数，解码成本始终按源分辨率付。真正能省的是两条：**① 帧内存上限**（软解态限制解码帧池 + 丢帧，省显存、防 OOM，不省 CPU）；**② 软解态抬高分辨率阶梯的 floor**（`VideoAdaptationPolicy` 已有带宽/帧健康驱动的降分辨率稳态，软解时应允许直接降到 1280×720 甚至 960×540——由发送端少编码才真省 CPU，并顺带省带宽）。
- **H264 收端参数集缓存（改判：S1 能力件，不是负载项）**：GameViewer 有 `h264_sps_pps_tracker`/`sps_vui_rewriter`，MiniRTC 只有 H265 侧缓存（`decode/h265_decoder_config.h:29` `std::array<std::vector<uint8_t>,3> parameter_sets_`），H264 收端确无独立 tracker。但"每帧重复解析 SPS/PPS 白烧 CPU"不成立：`decode/openh264/openh264_decoder.cpp:149` 直接 `DecodeFrameNoDelay`，参数集由 wels 内部缓存，MiniRTC 只在输出后读 `sBufInfo` 的宽高（`:157-159`）。它的真实价值是**在不解码的前提下判定"该帧能否作同步点"、感知分辨率变化、给 VUI 改写（rotation/timing）留入口**——即 S1 的前置能力。→ 并入 S1，不单独排期。
- **进程 GPU 调度优先级（事实成立，归 E1）**：`NvAPI` / `NvOptimusEnablement` / `AmdPowerXpressRequestHighPerformance` / `SetProcessGPUSchedulingPriority` 在 `src/` 零命中（第三轮复核）。它的语义是"被控端采集/编码不被集显时间片饿死"，与 S1/S2 的延迟旋钮无关，owner 归 E1（§4.2 E1 顺手项），S6 只保留"包进 nvcodec"的收尾，避免三处重复排期。
- **（撤销）"输出帧率跟随输入"已实现**：`media/video/encode/encoder_input_timing.h:20-56` 的 `EncoderInputCadence::Observe()` 按 ≥1 s 窗口统计真正进入 `Encode()` 的帧率，并以 `max_frame_rate` 为上限重发布；`ice_transport_controller.cpp:1132-1150` 调 `codec->SetInputFrameRate()`，`openh264_encoder.cpp:419-431 SetTargetFrameRate` 落到 `ENCODER_OPTION_FRAME_RATE`。剩下的是副作用而非缺口：`uiIntraPeriod` 按**帧数**计（`openh264_encoder.cpp:112`），fps 由 60 掉到 20 时同一个 120 帧 GOP 的**时间**长度会变成 6 s——S1 的短 GOP 必须按时间换算，不能按帧数写死。

**已实现，仅调参（勿重复造）**

- pacer padding 门控：MiniRTC `paced_sender.cpp:33-54`（构造时 `SetProbingEnabled(!disable_receiver_padding_probing_)`）与 `:316-323`（`GeneratePadding` 在 `disable_receiver_padding_probing_ && !has_local_video_` 时直接返回空）——与 GameViewer `disable_padding_in_non_probe_mode` 语义近似。`disable_receiver_padding_probing` 已在 `MiniRtcParams` 里，S0 要补的是其余 ALR 数值（`alr_budget_ratio/alr_enter/alr_exit/auto_probe_headroom/max_probe_bps/link_cap_reset_probe`）进同一入口做 A/B。
- 编码线程数（已实现，口径要改）：`openh264_encoder.cpp:121` `iMultipleThreadIdc = min(hardware_concurrency()/2, 8)` 与分辨率无关——32 核机跑 1080p 屏幕内容会占 8 线程，属白烧。桌面场景建议改为按像素数取 `min(clamp(像素数 / 1.5M, 2), 4)`；`iMaxNumRefFrame` 目前未显式设置（wels 默认随 LTR 自动调整），S3 启用 intra-refresh 时再联动核对。

**架构级（借鉴对象记录，暂不排期）**

- 能力探测独立子进程：`StreamerCodecDetector.exe` + `BatchProbeForAdapter`（`win::device`）+ `config/streamer/{encoder,decoder}_codec_capability_cache.json`——NVENC/AMF SDK 加载与适配器枚举移出主进程热路径、结果落盘跨会话复用。S6 做能力缓存时照此形态（主进程内探测 vs 子进程隔离，实测启动耗时后定）。
- 健康守护进程：`GameViewerHealthd.exe` + `log/Healthd` 独立日志——主进程崩溃自动拉起/上报，远程无人值守场景的运维件，不属本轮。
- 日志 IO（**原文有误，第三轮已修正**）：CrossDesk 已是 `rotating_file_sink_mt("<dir>/<logger>.log", 5 MB, 3)`（`apps/desktop/src/log/rd_log.cpp:93-94`），上限 20 MB、跨重启复用同一轮转集。GameViewer 的增量只是"加密 + 计数文件"，与负载无关；剩余可选项仅 `flush_on(info)` 的写盘频率（`:109`），交给 S7 的值班策略决定。
- 控制面微优化：`kcp_sn_bitmask`（dckcp RSFEC 用 SN 位图描述覆盖，头部比 RS 矩阵小）、RRTR（`reached maximum number of stored RRTRs`，少量 RTCP 换精确 RTT）——数据通道 FEC/RTT 反馈的远期项。

#### S5 GoogCC 突发感知（2-3 周，代价最高，放最后）

- `qos/`：新增 `link_pressure_detector`（双阈值滞回）、`pearson_pressure_channel`（延迟-码率相关性）、`aimd_burst_size_control` + `burst_group_tracker`（突发组聚合，防 trendline 误判 overuse）、`loss_observation_band`——目录里确认一个都没有。
- 顺带（撤销项的残差）：`fec_adaptation_controller` 的 `kCongested` 触发源接入 pacer overuse 信号，对齐 GameViewer 的 `fec_suppress_video_ratio` 语义（当前是 RTCP 丢包率驱动）。
- 验收：Wi-Fi 突发（游戏流量/下载并存）下 bitrate 估计不下探、`MaintainResolution` 保持率提升。

### 4.4 P3 产品功能线（crossdesk 主仓，第 1 周起可并行）

#### E2 硬件光标（≤1 周，推荐先做——手感收益/成本比最高）

- GameViewer 证据：`hardware_cursor`/`hw_cursor`、`cursor_type`、`MouseCursor@capture`、`DxgiFrameGraphicPreprocessor::DrawPasses`、客户端 `ConnectionCustomCursor`。
- CrossDesk：`screen_capturer_dxgi.cpp` 已含 `captured_cursor_state.h`；DXGI duplication 支持 `IDXGIOutputDuplication::GetFrameInfo` 的 pointer position/shape metadata。
- 实施：被控端采集不烧录光标（`DrawPasses` 语义=预处理阶段合成，可关），控制端按 metadata 在 `slint_video_presenter` 上层叠加本地渲染光标（`video_geometry.h` 已有坐标映射）；自定义光标形状走 data channel 消息（`ConnectionCustomCursor` 语义）。
- 验收：指针移动无采集帧率量化台阶；游戏内光标无撕裂。

#### E4 ViGEmBus 游戏手柄虚拟设备（1-2 周，参考 Sunshine）

- 依据：GameViewer 发布包 `bin/drivers/ViGEmBus/{ViGEmBus.sys,inf,cat}`——与 Sunshine 用同一开源驱动（Nefarius，Xbox 360/One 虚拟手柄），说明 GameViewer 的 XInput 模拟（`XInput9_1_0.dll` 转发）不需要自研内核驱动。
- 实施（照 Sunshine 的 vigem 客户端模式）：
  - 引入 `ViGEmClient`（用户态 DLL，随安装包分发 `ViGEmBus.inf/sys/cat`，首次安装 `devcon`/`pnputil` 签名驱动）。
  - `platform/windows/input/` 新增 `gamepad_injector`：`ViGEmAllocTarget(VIDEM_TARGET_TYPE_XBOX_360|XBOX_ONE)` + `ViGEmTargetState` 增量上报（按钮 bitmask + 左右触发器 + 摇杆），data channel 传结构化手柄状态（wire 层加 `gamepad` 消息类型，`libs/wire` 扩展）。
  - 控制端枚举本地 XInput（`XInputGetState`）转发；被控端虚拟设备对 DInput/XInput 游戏呈现为真实手柄。
- 验收：Steam/原生 XInput 游戏识别虚拟手柄；输入 RTT 与键鼠同量级。

#### E3 虚拟显示 DPI/分辨率档位（≤1 周）

- GameViewer：自研 IDD + `config/server/*.ini`（`super_screen`：`width/height/resolution_type/dpi_<w>_<h>` 多档，如 2560x1600@175、3840x2160@300）。
- CrossDesk：`virtual_display/usbmmidd_*`（usbmmidd_v2 自带于 `resources/windows/usbmmidd_v2`）。
- 实施：`virtual_display_provisioner` 补分辨率×DPI 组合枚举与 `ChangeDisplaySettingsEx` 设分辨率 + `DisplayConfigSetDeviceInfo(DISPLAYCONFIG_SET_DPI)`（必要时 `DISPLAYCONFIG_SET_DPI_SOURCE=FORCE`）设 DPI（GameViewer 服务端导入表已证实此组合），存 per-device ini 段（照 `dpi_<w>_<h>` 键格式）。
- 验收：与 GameViewer 相同的分辨率/DPI 矩阵可选。

#### E6 安卓控制端远程叠加层 UI（1-2 周，静态证据已齐，按需裁剪）

- 逆向对象：`uuyc_4.50.0.apk`（28.7 MB）进入远程桌面后的屏幕叠加层——工具栏 + 悬浮虚拟键 + 手势引导。
- APK 结构事实（已拆包验证）：UI 为 **Jetpack Compose/KMP**（`res/layout/` 空、`assets/composeRes/{app, kmp-keyboard, kmp-widget, plugin-*}/`、`META-INF/androidx.compose.*.version`）；`classes.dex` 9.4 MB + `classes2.dex` 9.2 MB **明文 `dex\n038`**（未加壳）；仅 `assets/39285EFA.dex`（71 KB，密文头）+ `lib39285EFA.so` 是加固辅助壳；视频栈为安卓版 `libstreamer.so`/`libstreamer-jni.so`（同 `nrd-streamer`），输入 `libinputmanager(_jni).so`。
- **零反编译已拿到的三层证据**：
  1. **悬浮键 schema**：`assets/vkplan/default_vk_plan.json` = `[{config_info{name,source}, virtual_keys[13]}]`，字段 `type ∈ {single_key, direction_swipehold, directional_mouse_scroll}`、`label/display_name/description`、`icon{position{rel_x,rel_y(0-100 百分比, layout:"global"), radius, visibility}, extra{press_and_lock, press_can_be_dragged, sensitivity}}`。默认方案含 wasd 摇杆（radius 70）、左键/右键（radius 18）、Alt/Ctrl/1-4。
  2. **工具栏按钮清单**：`assets/composeRes/app/drawable/ic_toolbar_*` 命名即语义——`exit_remote/display/keyboard/mouse/floatwindow/into_floatwindow/fullscreen/hide_toolbar/more/lock/lock_desktop/auto_lock/auto_unlock/annotation/microphone_enable|disable/audio_on|off/gamepad/gesture_guide/switch_channel/view_only/rotation/desktop/mac/control_center/advanced_options/duration/boot_16/shutdown/reboot_16/mobile_data/item_selected_20`；网络角标 `ic_network_{good,normal,bad}_18|21`；鼠标模拟选择器 `ic_pointer_{left,middle,right,roller}(_selected)`；手势引导 `gesture_{drag_mouse,scale,scroll_roller,change_screen,guide_line}`；`bg_remote_assistance`。
  3. **开关行为语义**：`resources.arsc` **149 个** distinct `toolbar_*` 配置键（第四轮重测，原文 108 为解码过滤后子集；`simulate_mouse_fail_{driver,system,unknown}`、`keyboard_right_ctrl_to_{win,cmd}`、`right_alt_to_esc`、`vk_other_simulate_vibrate`、`privacy_screen_{black_screen,off_display,not_supported_desc}`、`mouse_setting_lens_sensitivity`、`float_window_show_on_toolbar_tips`、`annotation_open_failed_locked`、`auto_unlock_description_macos`…）。
- 实施路径（**uiautomator 先行，jadx 兜底**）：
  - 快路：真机连 `adb shell uiautomator dump` 抓远程会话中的实时视图树（Compose semantics → 无障碍节点的 bounds/content-desc/层级）+ 录屏逐帧对照，还原工具栏排布（左侧竖条 or 底 bar、折叠 `more` 二级面板、`hide_toolbar` 自动收起热区）与悬浮键拖拽/缩放/双击交互。
  - 慢路（仅当快路缺逻辑时）：装 jadx（当前仅有 `cfr-0.152.jar`，不能读 dex）反编译 `classes*.dex`，定位 session/toolbar/vk 包（注意 `39285EFA` 壳的 71 KB 辅助 dex 运行时才解密，静态分析可能漏其内的逻辑；uiautomator 路线天然规避）。
- CrossDesk 落点（无需引入 Compose）：`apps/android/app/src/main/java/cn/crossdesk/mobile/` 已有 `SessionControls`、`VirtualMouseBar`、`RemoteShortcutPanel`、`GamePadView`、`RemoteKeyboard`、`RemoteViewport`、`RemotePrivacyScreen` 等 View 骨架——把 `ic_toolbar_*` 清单映射进 `SessionControls` 面板、`vkplan.json` schema 驱动新增 `VirtualKeyOverlay` View（百分比坐标 + radius 圆形热区，`press_can_be_dragged/press_and_lock` 状态机），图标资源从 `composeRes/app/drawable/` 直接提取 png/webp。
- 验收：悬浮键可按 `default_vk_plan.json` 同格式存档/加载；工具栏动作与 GameViewer 语义一一对应（退出/显示设置/键盘/鼠标模拟切换/浮窗/锁定/标注/重启关机等）。
- 可裁剪性：三层证据相互独立——只做悬浮键（仅证据 1）或只做工具栏（证据 2+3）均可，按需选取。

#### S6 首帧加速与策略（1.5-2.5 周，可后置）

- ICE 前 UDP `preflight` 探测 RTT（对齐 `ExecutePreflight`），信令并行 DNS（`async_dns_resolver` 语义）。
- 启动时 codec capability 探测缓存落盘（`encoder/decoder_codec_capability_cache.json` 语义），跨连接复用；探测形态照 GameViewer 独立子进程（`StreamerCodecDetector.exe` + `BatchProbeForAdapter`）把 NVENC/AMF SDK 加载移出主进程热路径（见 S7"架构级"）；服务端可下发按 GPU 型号的 H265 禁用规则（`streamer-config.json` 语义）。
- 可选：QUIC DataChannel 替代 KCP 观察项（`SetProcessGPUSchedulingPriority` 已归 E1/S7，此处不重复排期）。
- **落地状态（首帧第一段打点，2026-12-04）**：`rtp_video_receiver.cpp` 在第一个 RTP 包到达时记下时刻，第一帧交给解码器时打一次 `First frame: wire_to_frame=…ms size=… keyframe=…`——这是"首帧时间"里**可归因于接收侧**的那一段（等关键帧 + 装配）。发送侧（采集→编码→出网）用 S0-B 的帧龄反推，中间的解码与呈现由桌面端 `video_latency.h` 的 `received→presented` 覆盖。三段合起来才是完整首帧账本；在此之前 S6 的验收只有"首帧时间 ↓"一个数，无法定位。
- **落地状态（发送侧首帧，2026-12-04）**：`ice_transport_controller.cpp` 在 `StreamContext` 记首帧送入编码器的时刻，编码回调第一次触发时打 `First frame: submit_to_encode=…ms keyframe=…`——即**编码器冷启动**（首个 IDR 的编码耗时）那一段。与接收侧的 `wire_to_frame`、S0-B 的 `Send egress frame age`、桌面端 `received→presented` 拼起来，"首帧时间"第一次能被拆到段。注意 `EncodedFrame::EncodedTimestamp()` 在 Windows 编码器里没人写（只有 Android 写），所以不能靠帧自带时间戳反推，必须像这样在回调里取当前时刻。
- **落地状态（建链段，2026-12-04）**：`ice_transport_controller.cpp` 在构造时记 `link_began_ms_`，ICE 首次 READY 记 `ice_ready_ms_`，DTLS 握手完成记 `dtls_ready_ms_`，传输首次可用时打一次 `Link setup: ice=…ms dtls=…ms total=…ms relay=…`。三段与首帧两段拼起来，S6 的"首帧慢"可以定位到建链、编码冷启动、线上还是呈现。
- **落地状态（编码器预创建，2026-12-04）**：`ice_transport_controller.cpp` 新增 `PreCreateVideoEncodersOnReady()`，在 `UpdateMediaTransportState()` 首次判定传输可用时调用——按协商桌面分辨率（`video_resolution_width_/height_` → `FitVideoResolution` 两步，与首帧路径同一套公式）在编码队列里预创建各视频流编码器，把 MFT/NVENC 激活与码流配置从"首帧 submit-to-encode"路径挪到"等第一帧采集"的并行窗口里。首帧仍走 `PrepareEncodeResolutionForFrame`，分辨率不符时按既有 settings-change 路径重配，帧路径不新增约束；`force_i_frame` 与 S0-B 打点不受影响。验证方式：连接后对比 `First frame: submit_to_encode` 与 `WMF encode cold start: duration` 两段（后者应基本不变，前者应下降约编码器激活段）。

#### E5 GPU 型号策略表（0.5 周）

- 移植 `streamer-config.json` 语义（`GTX\s*6..9`/`NVIDIA\s*QUADRO` 正则禁 H265、按 brand/model 限解码）到 CrossDesk 配置：`config_center` 加 `disable_h265_codec` 规则段，本地匹配 `GetGraphicCardInfoFromWmi` 等价的 WMI 查询。

### 4.5 读日志：`scripts/latency_report.ps1`

S0 之后打点已经散在十一处，但要回答"这一轮到底慢在哪"得同时看十一行日志。脚本把它们收成一段输出：

```powershell
.\scripts\latency_report.ps1 -Path logs\crossdesk.log            # 全部通道
.\scripts\latency_report.ps1 -Path logs\crossdesk.log -Channel video-1
```

它认这十一种行（都无需改代码，现有构建就有）：

| 行 | 回答什么问题 | 何时才有 |
| --- | --- | --- |
| `Send egress frame age: channel=… avg_ms=… p95_ms=…` | 采集到出网的总帧龄，按通道，另给出峰值 | 发布构建 + 有活动会话（S0-B） |
| `DXGI capture path: … map_miss_percent=… driver_cpu=…` | 采集段是 GPU 直通还是 CPU 中转，各段多少 | 采集在跑（E1-c） |
| `NVENC upload: avg_us=…` | 纹理上传段 | 只在 `USE_CUDA=1` 的构建里有 |
| `Awaiting keyframe: … max_ms=… over_2s=… buckets[...]` + `Awaiting keyframe window: p50_ms=… p95_ms=…` | 丢包后等了多久关键帧（S1/S2 的判据）。窗口行给最近 64 次的 p50/p95——分桶只给边界，P95 要分布内的位置 | 发生过恢复（S1 打点） |
| `Recovery retry budget: retries=… schedule=… rtt_ms=…` | 自适应重试在切换档位 | 开了 `adaptive_recovery_retries`（S2） |
| `Recovery hard deadline clamps the retry schedule` | 截止把重试表截短了（说好的 4 次只发得出 3 次） | 同上 |
| `Recovery epoch N released (previous=…, keyframe=…, waited_ms=…)` | 丢包放弃之后，携带新代次的关键帧究竟有没有到、隔了多久——S1-B2 的直接证据。`waited_ms` = 进入等关键帧到新代次帧放行的时长，-1 表示当时不在等待；脚本对 ≥0 的样本报 `avg_wait_ms` | 开了 `recovery_epoch_extension` 且发生过代次切换（S1-B2 打点） |
| `ICE path usable: checks=… selected_pairs=…` | 打洞重试了几轮、选中过几条路径——区分"没打通"与"本来就只给了 relay" | 每次 ICE 首次可用 |
| `ICE candidates ready: local host=… srflx=… prflx=… relay=… \| remote …` | 双方各提供了哪几类候选——`relay=0` 却选中 relay 说明本端没有直连候选 | 远端 gathering 完成时 |
| `Link setup: ice=…ms dtls=…ms total=…ms relay=…` | 建链三段各花多久、走的是直连还是中继（S6） | 每次建链一次 |
| `First frame: submit_to_encode=…ms` / `First frame: wire_to_frame=…ms` | 首帧的编码冷启动与接收侧线上段（S6） | 每次会话首个关键帧 |

用法上有一条容易踩：`Send egress frame age` 里 `samples` 是 10 s 窗口的帧数，若远小于 `帧率 × 10`，说明发送侧根本没按预期频率出帧（编码掉帧或渲染没跟上），先看这个比值再看延迟。
### 4.6 明确不做（Non-goals）

- **音频**：`nevaudio.sys` 内核虚拟音频与 AEC3 管线差异维持现状（WASAPI 已达标），本轮不投入。
- **自研内核输入驱动**（`uuycinput.sys` 的 multi_mouse/pen 级注入）：`SendInput` + ViGEmBus（E4）覆盖键鼠+手柄主路径，不引入签名驱动运维成本。
- **自研 IDD 驱动**：沿用 usbmmidd（E3 补档位），不换 `GameViewerIddDriver`。
- **信令替换**：保留 CrossDesk Server WSS 体系，不引入 UU 房间/token/GeoIP。
- **SCTP 栈**：MiniRTC 数据通道已是 KCP-over-RTP，不引入 dcsctp。
- **"完整帧超车"**（决策记录）：上一版曾提出"队头未完成时放行后续完整 delta"。不做的理由：H.264 P 帧总引用前片，放行等于把断链帧喂给解码器（花屏直到下次刷新），并使 `awaiting_keyframe_` 防御与 `nack_->ClearUpTo()` 语义失效。延迟收益已由 S2 的 hard 压缩 + S1/S3 的同步点缩短覆盖。
- **OpenH264 LTR**（暂缓）：上游在 `SCREEN_CONTENT_REAL_TIME` 下禁用 LTR，须 fork wels；除非出现软编低延迟硬需求，否则不投入（详见 S3）。

## 5. 里程碑与验证口径

**M 线**（minirtc 传输，需上游 PR）与 **E 线**（crossdesk 端侧，主仓直接合入）并行；M 线内部 P1 串行、P2 可插空。

| 批次 | 线 | 阶段 | 周期 | 关键产物 | 验收指标（相对 S0 基线） |
| --- | --- | --- | --- | --- | --- |
| P0 | M | S0 | 3-5 天 | 发送侧三段打点 + 常量进 `MiniRtcParams` | 基线 P50/P95 分段表 |
| P0 | E | E1 | 0.5-1 周 | D3D11 采集→编码零拷贝核对 | `capture→encode_submit` ↓ |
| P1 | M | S1 | 1 周 | 同步点契约（短 GOP + 非 IDR 同步点） | `awaiting_keyframe_` 直方图无 >2 s 样本（恢复 P95 ≤ 500 ms 为 P1 批次项，见 §4.2） |
| P1 | M | S2 | 1-2 周 | hard/重试表联动下调 | 等放弃段 P95 ≤ 200 ms、IDR ≤1/s |
| P1 | M | S3 | 1-3 天 spike + 1.5-2 周 | NVENC intra-refresh 接线（spike 通过才排） | 卡顿 P95 ≤ 300 ms、IDR 尖峰 ↓50%、码率方差 ≤S1 末期 60% |
| P2 | M | S4 | 数天 | 屏幕内容编码调参（MinQp/AQ/complexity/NVENC AQ） | 文本清晰度持平、码率 ↓ |
| P2 | M | S5 | 2-3 周 | 压力检测 + 突发控制 + FEC 抑制源 | 分辨率保持率 ↑ |
| P3 | E | E2 | ≤1 周 | 硬件光标（metadata + 本地叠加） | 光标跟手、无撕裂 |
| P3 | E | E4 | 1-2 周 | ViGEmBus 手柄 | XInput 游戏识别虚拟手柄 |
| P3 | E | E3 | ≤1 周 | usbmmidd DPI/分辨率档位 | 对齐 GameViewer 档位矩阵 |
| P3 | E | E6 | 1-2 周 | 安卓叠加层 UI（uiautomator 先行） | 工具栏/悬浮键语义对齐 |
| P3 | M+E | S6/E5 | 1.5-2.5 周 | preflight + 能力缓存 + GPU 策略表 | 首帧时间 ↓ |
| P4 | M+E | S7 | 1-1.5 周 | 软解态帧内存上限 + 分辨率 floor + 编码线程数口径 | 挂机 CPU ↓、私有提交 ↓、软解不 OOM |

**统一验证口径（三件套 + S7 资源占用，任何阶段都按这个报）**

1. **延迟**：分段 P50/P95 表（`capture / encode / pacer / network / assemble / decode / present`），局域网与弱网（`netem` 100 ms + 2% 丢包 + 抖动）各一组。
2. **稳定性**：每分钟 freeze 次数、单次卡顿时长 P95、`awaiting_keyframe_` 持续时长直方图、"破损可见时长"P95。
3. **码率/清晰度**：平均码率、码率方差、每秒 IDR 次数、`MaintainResolution` 保持率、文本场景 SSIM/VMAF（可选，用于 S4/S5 的清晰度判定）。
4. **资源占用（S7 专用，静态桌面挂机 10 min 采样）**：被控端进程 CPU 均值 ≤3%（1080p@30）、私有提交 ≤1.2 GB、GPU 3D 引擎占用 ≤5%；控制端软解态 CPU ≤25%、解码帧内存 ≤256 MB。采样用 S0 的进程计数器（`GetProcessTimes`/`Private Bytes`/PDH `GPU Engine`），与延迟表同一次运行采集，避免单独压测失真。

**单测**：`minirtc/tests/` 原本只有"手编独立程序"集合（如 `tests/io_statistics_bitrate_test.cpp` 顶部注释直接给出 `c++ -std=c++17 -pthread -I… -o …` 的编译命令），`fec/`/`peerconnection/`/`libdatachannel/` 下是联调用例与 helper，**没有 gtest**。第七轮补了第一个带构建入口的用例：`tests/rtp_packet/recovery_epoch_test.cpp` + xmake target `minirtc_recovery_epoch_test`（`set_default(false)`，不参与默认构建，显式 `xmake build minirtc_recovery_epoch_test` 才编译），覆盖两字节 profile 解析、32 位对齐填充（含单字节 `0x00` 填充）、元素越界拒绝、12 字节块布局、与 abs-send-time 互斥，当前 23 条断言全过。后续"S1 的同步点判定需覆盖 IDR / intra-refresh 完成帧 / LTR 恢复帧 / 普通 P 帧四类"仍待 B2 接进放行条件后补用例。E4 需在 `libs/wire/tests/` 补 `gamepad` 消息编解码用例。

## 6. 风险

- **S1 与 S3 的耦合**：S3 的 intra-refresh 若在 S1-B 之前上线，会出现"丢一次包冻结到下一个周期性 IDR"（当前 `key_frame_interval_=3000` ≈ 50 s @60 fps）。**顺序不可颠倒**，且 S1-A（短 GOP）是硬性兜底。另：intra-refresh 在 MiniRTC 无先例（GameViewer 硬件路径亦未做，第五轮），S3 须先过 spike gate 再排期。
- **S2 截止调参**：`hard` 下调后若早于"最后一次 RTX 预计返程"，会把延迟收益换成 IDR 风暴。判据不是绝对 ms，而是"放弃时刻 ≥ 重试表最后一项 × RTT + 余量"；验收必须同时看 P95 与 IDR 率（两者是帕累托关系，不可要求同时下降）。
- **NVENC intra-refresh 驱动约束**：`enableIntraRefresh` 对多 slice / RC 模式 / bitstream 校验有约束，且与 `NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY` 的组合需在目标驱动（含 H265，`NvEncoderCLIOptions.h:837-844`）实测；建议 S3 先做 H264 单驱动验证。
- **intra-refresh 的码率抬升 vs `MaintainResolution`**：刷新带每隔 `intraRefreshPeriod` 把一批 MB 按 intra 编码，瞬时码率必然上跳；在 `MaintainResolution` 偏好下会被 `VideoAdaptationPolicy`/pacer 读成带宽压力，可能触发降分辨率或 pacer 拒绝 —— 与 S2 的"IDR ≤1/s"、S5 的"分辨率保持率 ↑"互相拉扯。S3 验收必须三条同时看（IDR 次数 / 卡顿 P95 / 分辨率保持率），不能只看 IDR 次数。
- **OpenH264 LTR 成本**：上游在 `SCREEN_CONTENT_REAL_TIME` 下强制关闭 LTR，需 fork wels 并自维护 xmake 构建；已列为暂缓项。
- **MiniRTC 为独立 submodule**：PR 需上游合入节奏，crossdesk 主仓以 submodule bump 同步。
- **ViGEmBus 驱动分发**（E4）：内核驱动需签名安装（`pnputil`），UAC/企业环境可能拦截；参照 Sunshine 的安装器流程，失败时降级为"无手柄支持"而非阻断连接。
- **S5 公式细节**：`pearson_pressure_channel` 的具体统计窗口/阈值是 nrd 私有的，近似实现若 A/B 打不平基线，再对 `link_pressure_detector` 对应函数做定向 Ghidra 反编译（有界、几个 KB）。

## 7. 校准记录

### 第一轮（2026-12，初版逆向快照 → 代码实况 v2）

| 初版结论 | 代码实况 | 处置 |
| --- | --- | --- |
| P3「缺 FEC/RTX pacer 预算记账」（2 周） | `paced_sender.h:83-141` 已实现另一形式：FEC 按流+总量双预算、`fec_budget_managed_`、RTX 准入/发送双预算、`deferred_rtx_`、`RtxDropStats` 10 类原因 | **撤销**，省 2 周；仅"overuse 信号触发抑制"残差并入 S5 |
| P1「接收端 playout-delay 钳制」（1 周） | 接收端无 jitter buffer，playout-delay 语义无落点；等效物是帧装配队头阻塞（soft/hard 截止 + `kMaxFrameAssemblyMs=1500`） | **重定向**（v3 再次修正，见下） |
| P0「从零建分段打点」（0.5 周） | 渲染侧 `video_latency.h:25-132` 五段 + `pending_at_commit`/`drawable_wait` 已有；发送侧 `ice_transport_controller.cpp:1646-1671` 聚合已有 | **缩到 3-5 天**，只补 capture→encode_submit→encode_done→pacer_exit |
| P2「LTR 只在 OpenH264」 | NVENC `enableLTR`/`enableIntraRefresh`（`NvEncoderCLIOptions.h:706/837`）可用且为主流路径 | **调序**：NVENC intra-refresh 先行 |
| （未列出）延迟类参数缺失 | `minirtc.h:528-609` 无任何 deadline/burst/interval 可调项 | **新增 S0 参数化**（前置） |
| （未列出）屏幕内容编码细节 | `iMinQp=18`、AQ 关闭、complexity 切换、NVENC `enableAQ`、`kMaxDecodeBacklog=2`、直连 burst 40 ms vs 中继 5 ms | **新增 S4 调参项** |

### 第二轮（v2 → v3，聚焦"延迟优化到底动哪个旋钮"）

| v2 结论 | 代码实况 | 处置 |
| --- | --- | --- |
| S1「完整帧超车」+「限超软截止才放开，可回退」 | `:1344` 超时即 `awaiting_keyframe_=true`，`:1259-1268` 主动丢弃其后完整 delta，`:1269-1271` 只接受 IDR；超车等于喂断链 P 帧 | **撤回**，列入 Non-goals 并记录理由 |
| S1「截止按帧间隔收」，公式作用于 soft | soft 只做 NACK 升级与 soft FIR（`:1299-1312`），不让帧出队；出队由 hard（`:1296-1297`，下限 350 ms）决定 | **改旋钮**：hard + NACK 重试表成对下调（S2） |
| §6「H.264 非 RPR 场景超车安全」 | P 帧总引用前片，IPPP 下不成立；真实机制是 error concealment + 破损持续到下次刷新 | **删除该安全判断**，改为"不超车"决策 |
| S2「NVENC intra-refresh 先行」 | 但 `IsH264KeyFrame` 只认 NAL type 5（`:40-60`），intra-refresh/LTR 帧无法解除 `awaiting_keyframe_` | **前置新增 S1 同步点契约**，S3 依赖 S1 |
| S2「OpenH264 LTR 兜底」 | 上游 wels 在 `SCREEN_CONTENT_REAL_TIME` 下强制关 LTR，需 fork；MiniRTC 正是该 usage type | **降级为暂缓/不做** |
| S1 验收「P95↓ 且 IDR 率 ↑0」 | 与 §6 "IDR 风暴"风险互斥，二者是帕累托关系 | **改为三件套口径**（卡顿时长/IDR 频率/破损时长） |
| §2 表与 §1：playout-delay、FEC/RTX 行 | 与已撤销/已重定向结论冲突；「见 §4.3」引用失效 | **全表更新 + 交叉引用修正** |
| 优先级：S0-S4 + E1-E6 混排 | P1 内部依赖强（S1→S2/S3 契约耦合），E 线完全独立 | **重排为 P0-P3 三轨**，保留全部范围 |

### 第三轮（v3 → v4，系统负载项逐条核实）

| 新增负载项 | 代码实况 | 处置 |
| --- | --- | --- |
| 「软解 fallback 分辨率/内存钳制」 | 零命中成立；但 Windows 上 H264 软解回退是 `OpenH264Decoder`（`video_decoder_factory.cpp:140/:165`），wels 无 lowres 参数，"降档解码"无法落地 | **改做法**：只保留帧内存上限（省显存）+ 软解态抬高分辨率阶梯 floor（让发送端少编码才省 CPU） |
| 「H264 收端 SPS/PPS tracker」省 CPU | `openh264_decoder.cpp:149` 走 `DecodeFrameNoDelay`，参数集由 wels 内部缓存；H264 的 SPS/PPS 通常只随 IDR 出现 | **改判**：并入 S1 作为"同步点判定/分辨率变化/VUI 改写"能力件，不作负载项 |
| 「输出帧率跟随输入」缺失 | `encoder_input_timing.h:20-56` `EncoderInputCadence` + `ice_transport_controller.cpp:1132-1150` `SetInputFrameRate` + `openh264_encoder.cpp:419-431` 已实现 | **撤销**；只留副作用提醒：`uiIntraPeriod` 按帧数计，fps 变化会让 GOP 时间漂移，S1 需按时间换算 |
| 「日志轮转上限」待补 | 已是 `rotating_file_sink_mt(…, 5 MB, 3)`（`apps/desktop/src/log/rd_log.cpp:93-94`），上限 20 MB | **撤销**，只留 `flush_on(info)` 写盘频率可选项 |
| 「进程 GPU 调度优先级」 | 零命中成立，但同一件事在 E1/S6/S4附 三处重复排期 | **合并 owner 到 E1**，S6 只留 nvcodec 收尾 |
| 负载项与清晰度主线同批（塞在 S4 附） | 负载项只依赖 S0、与 S1-S3 契约无关，且收益是"长时间挂机/低配控制端" | **独立为 P4/S7 轨**，§4.0 与 §5 均加行 |

### 第四轮（v4 → v5，GameViewer 侧字符串证据复核）

前几轮的核实都压在 CrossDesk 侧"有没有"上，本轮补查 GameViewer 侧"声称存在"的原始证据（`strings -c` 计数）：

| v4 声称（GameViewer 证据） | 复核结果 | 处置 |
| --- | --- | --- |
| §2 帧同步点行：`frame_is_keyframe` + RFI/PLI 语义 | `frame_is_keyframe` 0 命中；`rfi` 18 次均为大小写不敏感子串误配（`allOrFirstTier`/`VPPColorFill`/`Starfield`），无 RFI 反馈格式串 | **作废重写**：改引 `WebRTC-SpsPpsIdrIsH264Keyframe` field-trial、`idr_pic_id is invalid`/`nal_type < 32` 断言、LTR `feedback_type`/`uiIdrPicId` marking/recovery |
| §2 NvEnc 行：`enable_intra_refresh` 相关参数与 RFI 反馈链 | `enable_intra_refresh`/`intra_refresh`/`intraRefresh` 全 0——**GameViewer 的 NVENC 路径没有 intra-refresh**；其恢复全走 fork-wels LTR（恰为本文"暂缓"项） | **改判证据来源**：S3 的 intra-refresh = MiniRTC 现成旋钮的等效推导，非 GameViewer 实证做法；§4.2 S3 加归因预案（不达预期时回退 wels LTR 对照） |
| E6：arsc 108 个 `toolbar_*` 键 | distinct regex 重测 = **149**（108 系早期解码过滤子集） | **数字修正**，证据性质不变 |
| §2/§4 其余全部 `*.cc` 路径与参数名（`loss_observation_band`/`link_pressure_detector`/`aimd_burst_size_control`/`burst_group_tracker`/`pearson_pressure_channel`/`unified_aimd_rate_control`/`quic_data_channel`/`dckcp_transport`/`h264_sps_pps_tracker`/`h265_vps_sps_pps_tracker`/`sps_vui_rewriter`/`rsfec_sender`/`VideoDecoderSoftwareFallbackWrapper`/`max_decoder_frame_memory_length`/`enable_stable_playout_delay`/`disable_padding_in_non_probe_mode`/`Auto correcting Output Framerate`/`uiIntraPeriod`/`GetHwSchStatus`/`BatchProbeForAdapter`/`ExecutePreflight`/`NativeUdpPreflightService`/`SetProcessGPUSchedulingPriority`/`GetGraphicCardInfoFromWmi`/`RemoteGuardContext`） | 逐项 ≥1 命中 | **确认无误**，维持原引用 |

结论：v5 的结构性决策（P0-P4 批次、S1 契约前置、S2 动 hard、S3 选 intra-refresh）不变；变化只在证据标注层——S3 从"GameViewer 做法"改标"等效推导 + 归因预案"，是本文档第一次明确"借鉴对象没做过某事但我们的栈有现成旋钮"的边界。

### 第五轮（v5 → v6，硬件路径恢复能力补查 + 指标口径收口）

第四轮只证到"无 intra-refresh"。本轮把同一批字符串往"恢复手段全谱"方向再扫一遍，得到一条改变 S3 定级的结论：

| 假设 | 字符串实况（`streamer.dll`，ASCII 全量） | 处置 |
| --- | --- | --- |
| GameViewer 硬件路径至少走 LTR | `enableLTR` 0、`NvEncLTR` 0、`enableIntraRefresh` 0 —— **硬件路径无 LTR 也无 intra-refresh** | 硬件路径的恢复只有按需 IDR：`ForceIntraFrame` 1、`IDR_INTERVAL` 3、`uiIntraPeriod` 9（动态改 IDR 周期） |
| S3 是"照抄 GameViewer" | 对方硬件路径根本没做，LTR 只在 wels 软件分支（`WelsBuildRefListScreen` 5、`bIsSceneLTR` 1） | S3 改判**首创**：加 1-3 天 spike gate；不通过即降级为 S1-A 短 GOP，不滑向 fork wels |
| S2 交付"卡顿 P95 ≤300 ms" | 该指标依赖 S3 摊薄"等 IDR"段，S2 单独达不到 | 改 S2 交付为"等放弃段 P95 ≤200 ms、IDR ≤1/s"；300 ms 移到 S3/批次验收（§4.0 的 S2 行、§5 的 P1 行同步修正） |
| S3"码率方差收窄"可验收 | 无可判定门槛 | 量化为"弱网 10 s 窗口方差 ≤ S1 末期 60%"+"pacer 队列 >100 ms 样本占比 ↓50%" |
| S7 软解钳制缺证据 | `max_decoder_frame_memory_length` ×3、`VideoDecoderSoftwareFallbackWrapper` ×1 命中 | S7 首条补注"对方媒体栈确有同名钳制" |
| E6 `toolbar_*` = 149 | `resources.arsc` 正则 `toolbar_[A-Za-z0-9_]{2,40}`：152 次 / distinct **149** | 确认 |

另修 §2 两行措辞：帧同步点行与 NvEnc 行都要写明"GameViewer 侧非 IDR 同步点能否解除等待无字符串证据"，避免后续把 S1-B 当移植项。

### 第六轮（v6 → v7，文档-代码对齐）

触发：复核时发现文档有三类漂移——行号锚点随代码演进失效、同一节内"信号载体"前后矛盾、旋钮计数落后于实现。逐条对照（行号为 2026-12-04 当前树）：

| 漂移点 | 文档原写法 | 代码实况 | 处置 |
| --- | --- | --- | --- |
| S1 行号锚点 | `:40-60` / `:1296-1297` / `:1344` / `:1374` / `:1259-1268` / `:1269-1271` | `IsH264KeyFrame` @ `rtp_video_receiver.cpp:52`；超时放弃 @ `:1460-1462`；置 `awaiting_keyframe_` @ `:1508`；丢完整 delta @ `:1422-1431`；放行判定 @ `:1432-1433`；清除 @ `:1451` | §4.2 S1 整段改写为实况 |
| 同步点信号载体 | "通过 SDP 或应用层信令下发" + "需走 `libs/wire` 版本兼容" | 已选定 RTP 头扩展（两字节 profile，元素 id 32），与 SDP/应用层信令无关 | 正文改回 RTP 扩展；删除 wire 版本协商说法 |
| 旋钮计数 | "八字段" | `TransportTuning` 九字段（多 `recovery_epoch_extension`） | §4.1 改九字段并补列 |
| S2 等放弃下限 | 表格写"≥ 350 ms"如常 | `HardFrameRecoveryDeadlineMsFromSchedule`（min 150 / max 600）在 `nack_max_retries > 0` 时取代旧直线 | 表格标注旧公式，配对公式为现行 |
| 未验证项 | 无 | 见下清单 | 新增「已落地但未验证」清单 |

### 第七轮（v7 → v8，给未验证清单补第一条证据）

触发：清单第 1 条"两字节扩展没有任何用例"，而 `minirtc/tests/` 没有任何构建入口，等于"写了代码也没人跑"。本轮把"能跑的证据"补齐，并顺手修掉写用例时暴露的解析缺陷。

| 事项 | 处置 |
| --- | --- |
| 测试入口 | 新增 xmake target `minirtc_recovery_epoch_test`（`set_default(false)`，默认构建不受影响）+ `tests/rtp_packet/recovery_epoch_test.cpp`，23 条断言全过 |
| 解析缺陷 | RFC 5285 §4.3 的填充是**字节级**的（id 0 保留），原实现只在 `id==0 && len==0` 时前进一字节，遇到"单个 `0x00` 填充 + 元素"会把下一字节当长度误读；改为 `if (id == 0) { ++offset; continue; }` |
| 用例覆盖 | 两字节 profile、单/双 `0x00` 填充、元素越界拒绝、12 字节块布局（profile/len/id/len/4 字节 epoch/2 字节填充）、与 abs-send-time 互斥、knob=0 时不追加扩展 |
| 仍未验证 | 没有抓过真实报文；只有"自写端 ↔ 自读端"闭环（`RtpPacketizerH264::BuildNalu` 出包 → `RtpPacket::Build` 解析），因此捕获不了"对端如何理解这 12 字节"

**「已落地但未验证」清单**（后续每轮只增不减，直到有数据；这是本文档第一次把"写了代码"与"验证过"分开记账）

1. **两字节头扩展未上过真实链路**：第七轮已补可执行用例（`tests/rtp_packet/recovery_epoch_test.cpp`，xmake target `minirtc_recovery_epoch_test`，23 条断言全过：两字节 profile 解析、单字节与双字节 `0x00` 填充、元素越界拒绝、12 字节块布局、与 abs-send-time 互斥、knob=0 时不追加扩展）。**剩余缺口**：①仍未抓过真实报文（应直连抓一次关键帧比对 12 字节块）；②解析器本轮按 RFC 5285 §4.3 把"id=0 即填充、逐字节前进"补上（原实现只在 `id==0 && len==0` 时前进，遇到单字节 `0x00` 填充会误读成 `id=0,len=<下一字节>`），这条改动本身没有被真实发送端验证过。
2. **epoch 只挂帧、不参与放行**：`PendingFrame::recovery_epoch` 有值，但 `:1432-1433` 的判定完全没读它；B2 所需的"当前 resync 代次"状态（`resync_seq`）尚不存在，`epoch > 当前代次` 这条比较规则没有落点。
3. **"旧对端逐字节不变"只覆盖发送方向**：knob=0 时不追加扩展，这一点成立；但接收侧 `RtpPacket::Parse` 新增了两字节分支，旧行为是"未知 profile → 返回 false → 整包丢弃"，现在会解析。对不发该扩展的对端无影响，对会发两字节扩展的对端属行为改善——两种情形都没有实测证据。
4. **首帧策略（S6）只有条目没有度量**：§5 的验收写"首帧时间 ↓"没有门槛，S0-B 的 `Send egress frame age` 也只覆盖稳态帧；开工前必须先补首帧分段打点（建连/首包/首解码/首呈现），否则"感觉快了"不构成验收。严格程度与本清单第 1 条一致。

### 第八轮（v8 → v9，S3 spike gate 实跑）

触发：§4.2 S3 的 spike gate 只停在"要做"，没有做过。本轮把它跑完，得到的是一个**否定结论**——这比留着一个"看起来可行"的假设更有价值。

| 事项 | 结论 |
| --- | --- |
| 能力探测 | `NV_ENC_CAPS_SUPPORT_INTRA_REFRESH`：H.264 = 1、HEVC = 1 |
| 配置接受 | `enableIntraRefresh=1` + period=60 + cnt=0/136，在 ULL + CBR 8 Mbps + 1080p60 + gop 3000 下**全部初始化成功** |
| `idrPeriod` | 生效：`idrPeriod=60` 变体 90 帧出现 2 个 IDR（其余 1 个） |
| intra-refresh 效果 | **无可区分差异**：三组开启的变体与关闭组帧字节 median 均为 2688（短 GOP 组 2713）、`intraMBCount` 合计 649148 / 649148 / 650446 / 655248，差 <1% |
| 度量本身 | `NV_ENC_LOCK_BITSTREAM::intraMBCount` 在本机不可信：关闭组也报 ~7600/8160 per frame，与 2.7 KB 帧长矛盾（疑头文件与驱动 API 版本不匹配） |
| 第二次度量 | `nvEncGetEncodeStats`（新增 `NvEncoder::GetEncodeStats(NV_ENC_STAT*)`）四变体 90 帧**全部查询失败**（`stats_ok=0`）；SDK 无 `enableStats` 开关，无法"补一个 flag" |
| 处置 | S3 **门禁按"未通过"处理**，不排实现；两条 intra-MB 度量都不可用，只剩解码侧判据（注入丢包 → 恢复帧数 / PSNR 回正）或降级为 S1-A 短 GOP + 按需 IDR |
| 解码侧判据 | `tests/nvenc/intra_refresh_decode_spike.cpp` + target `minirtc_nvenc_intra_refresh_decode_spike`：NVENC 编 60 帧 → 整帧丢第 10 帧 → openh264 解码 → 源 Y 平面 PSNR。自检 `no_loss` 49.6 dB（59/60 帧，harness_ok=1），证明闭环本身可信 |
| 解码侧结果 | `ir=off` 与 `ir=on(period=20)`（均 gop=3000）丢包后 PSNR 轨迹**逐帧完全一致**：24.16 / 23.84 / 22.23 / … / 17.81，平均 17.7 dB、最小 16.1 dB、50 帧内**无一帧恢复到阈值以上** ⇒ 两份输出是同一份码流，`enableIntraRefresh` 根本没生效（而非"效果不可观测"）；同时验证了 gop=3000 时"丢一帧漂移到流结束" |
| 定案 | **NVENC intra-refresh 在 MiniRTC 当前配置下不可用，S3 该路径判死**。后续只有 (a) S1-A 短 GOP + 按需 IDR（已排期，兜底）或 (b) 换注入点（逐帧 `NV_ENC_PIC_FLAG_FORCEINTRA` / fork wels），后者成本超 P1 |
| 附带产物 | 解码回放闭环（编码 → 丢帧 → 解码 → PSNR）可直接复用于 S1-B2 的"丢包后多少帧恢复"验收 |
| 附带产物 | `tests/nvenc/intra_refresh_spike.cpp` + target `minirtc_nvenc_intra_refresh_spike`；只读钩子 `NvEncoder::GetLastIntraMbCount()` 与 `NvEncoder::GetEncodeStats()`（供日后换驱动/换卡复测） |

### 第九轮（v9 → v10，S1-A 短 GOP 锚）

触发：第八轮把 S3 的 NVENC 路径判死后，§4.2 S1-A 成为唯一兜底，但代码里只有环境变量，没有产品侧可配的短 GOP 周期。

| 事项 | 结论 |
| --- | --- |
| 新增配置 | `screen_keyframe_interval_s`（`Settings` 段，`ConfigCenter::Load/Save` + `SetScreenKeyframeIntervalSeconds()`）：0 = 保持 3000 帧默认，非 0 钳到 **2-5 s** |
| 换算 | `ApplyTransportTuning()`：环境变量 `CROSSDESK_TRANSPORT_KEYFRAME_INTERVAL` 优先，否则 `seconds × video_frame_rate`（帧率未设时按 60 兜底），并打 `Screen key-frame anchor: interval_frames=... source=config\|environment` |
| 链路核实 | `MiniRtcParams.keyframe_interval_frames` → `minirtc_inner.cpp:79` → `PeerConnectionParams.transport_tuning` → `ice_transport_controller.cpp:115-117` `media_config_.key_frame_interval`（不是"写了但没人读"） |
| 局限 | 编码器建会话时读取，改值需重连；无设置界面入口，只能改 `config.ini` |
| 验证 | `xmake -y -j 12 crossdesk` → ok 48.1s（含 config_center 重编与链接）；端到端未实跑（需要一次真实会话看日志） |
| 踩坑 | 编辑工具会把 CRLF 工作副本整文件改写，`config_center.cpp` 一度出现 1140/1088 的假 diff；已用 .NET 写回 LF，最终 numstat 68/6 |

### 第十轮（v10 → v11，E1-b 去掉采集侧重复拷贝）

触发：§4.1 E1 审计把“去掉 `captured_nv12_frame.cpp` 那次整帧 memcpy”列为性价比第二项，且它不依赖任何线上协议改动，可以独立验证。

| 事项 | 结论 |
| --- | --- |
| 改动 | `CapturedNv12FramePool::Acquire(width, height)`（复用空闲缓冲回收，只 `resize`）；`CapturedNv12Frame::MutablePixels()`/`PixelBytes()`；`ConvertFrame()` 增加 `pool`/`out_frame` 两个参数并直接把 `ARGBToNV12` 写进池化帧；`drain_readback` 与 `deliver_cached` 改为 `cached_cpu.reset(converted_frame)`，失败分支显式 `Release()` |
| 收益 | 正常路径少一次 3.1 MB（1080p NV12）拷贝 + 一次池内分配，审计估算 0.4-0.6 ms/帧；`nv12_frame_` 仅在池失败时兜底 |
| 风险与核对 | 引用计数：`Acquire` 返回 1，`cached_cpu` 的 deleter 调 `Release()`；`DXGI_ERROR_WAS_STILL_DRAWING` 早退时 `out_frame` 仍是 nullptr；编译无告警 |
| 验证 | `xmake -y -j 12 crossdesk` → ok 47.6s；**实机未跑**，`Send egress frame age` 的前后对比待一次真实会话 |
| 剩余 | 无（E1-a/b/c 与 ④ 复核均已落地；④ 结论是"保留并计数"，`driver_cpu=` 长期为 0 时可据此删代码） |

### 第十一轮（v11 → v12，池化帧用例）

触发：E1-b 之后，“转换直写池化缓冲”成了正常路径，而池的布局与回收语义此前只有编译期保证——一旦 `Acquire` 少 `resize` 一次或用错容量，症状是花屏/越界，而不是编译错误。

| 事项 | 结论 |
| --- | --- |
| 改动 | 新增 `apps/desktop/tests/captured_nv12_frame_pool_test.cpp`（独立 `main()` + `Check()` 打印）与 target `captured_nv12_frame_pool_test`（`set_default(false)`，`add_files` 加用例与被测源码） |
| 覆盖 | 33 条断言：描述符 Y/UV 平面指针与 stride、`Acquire` 拒绝零与奇数尺寸、`CopyFrom` 拒绝空源/短源且只按几何拷贝、`max_cached_buffers=1` 时释放后的缓冲被下一次 `Acquire` 复用（指针相等）、`copy_to_nv12` 往返与短目标拒绝、`retain`/`release` 配平 |
| 结果 | `xmake -y -j 12 captured_nv12_frame_pool_test` → build ok 1.25s；运行输出 `all 33 checks passed`（exit 0） |
| 未覆盖 | `ConvertFrame` 的 D3D 段（`Map`/`ARGBRotate`/`ARGBToNV12` 与光标合成）需要设备与真实桌面；实机帧龄对比仍待真实会话 |

### 第十二轮（v12 → v13，GPU 光标合成的几何层）

触发：E1 剩余项里收益最大的是 GPU 侧光标合成（把光标画进 `source_` 再走 `VideoProcessorBlt`，从而不必为"光标可见"回读整帧）。但真正的风险不在着色器，而在坐标：虚拟屏幕原点、热点、DPI 缩放、边缘裁剪，任何一处错了都表现为"光标画歪"，且无法用编译期手段发现。

| 事项 | 结论 |
| --- | --- |
| 改动 | 新增 `apps/desktop/src/platform/windows/screen_capturer/cursor_composite_rect.h`：`CursorImageMetrics`（含单色光标高度折半）与 `PlanCursorComposite`（虚拟屏幕坐标 → 纹理像素、热点平移、四边裁剪、越界返回不合成） |
| 用例 | `apps/desktop/tests/cursor_composite_rect_test.cpp`（target `cursor_composite_rect_test`）：32 条断言覆盖热点平移、左右边缘裁剪、负原点副屏、跨屏跳过、隐藏/空句柄、零尺寸纹理、单色光标高度 |
| 结果 | `xmake -y -j 12 cursor_composite_rect_test` → ok 0.67s；运行 `all 32 checks passed` |
| 未覆盖 | 着色器绘制本身（`PSSetShaderResources` + 全屏三角 + 光标纹理采样）与 D3D 资源生命周期仍需真机；HDR/旋转路径未适配 |
### 第十三轮（v13 → v14，GPU 光标合成的像素层与渲染器）

触发：第十二轮只落了几何层，光标像素与 GPU 绘制仍是空白。

| 事项 | 结论 |
| --- | --- |
| 改动 | 新增 `cursor_bitmap_renderer.h/.cpp`（GDI → BGRA，单色光标用 DI_MASK 反转 alpha）与 `cursor_composite_renderer.h/.cpp`（D3D11 全屏三角 + 纹理采样 + alpha 混合 + scissor/viewport） |
| 用例 | `cursor_bitmap_renderer_test`（19 条断言）；`cursor_composite_renderer_test`（17 条断言：WARP 回读验证不透明替换、矩形外不变、50% 混合、越界裁剪、完全越界拒绝、空位图拒绝） |
| 结果 | `all 19 checks passed` / `all 17 checks passed` |
| 坑 | WARP 上不设 viewport 时 `Draw` 不产生像素；`PSSetShaderResources(0, 1, nullptr)` 在该环境直接 AV，须传指向空指针的地址；`ClearRenderTargetView` 分量顺序是 RGBA，对 BGRA 纹理断言要反过来 |
| 未覆盖 | 接线（为 `source_` 建 RTV 并在 `VideoProcessorBlt` 前调用渲染器）、HDR/旋转、真机帧龄对比 |

### 第十四轮（v14 → v15，把 GPU 光标合成接进采集路径）

触发：第十三轮渲染器没有任何调用者，`FrameCursor::draw` 仍然把每次光标可见的帧拽回 CPU。

| 事项 | 结论 |
| --- | --- |
| 改动 | `DxgiNv12Frames` 为 `source_` 建 RTV 并初始化合成器、新增 `Convert(texture, plan, bitmap)` 重载；`ScreenCapturerDxgi` 增加 `CROSSDESK_GPU_CURSOR` 开关与 `submit_desktop` 里的合成分支；`screen_capturer` target 补 `cursor_bitmap_renderer.cpp`/`cursor_composite_renderer.cpp` 与 `d3dcompiler` |
| 开关 | 默认关闭。开启后"光标可见"的帧走 GPU 合成，不再 `QueueReadback`；关闭时路径与旧版一致 |
| 构建 | `xmake -y -j 12 crossdesk` → `build ok`，`crossdesk.exe` 46 MB |
| 构建事故 | `crossdesk_ui.lib` 带 `/GL` 对象而主链接没带 `/LTCG`，MSVC 重启链接后报致命错误并删掉 exe；给 `crossdesk` target 补 `add_ldflags("/LTCG")` 后解决。随后 `LNK2001`（三个新符号未解析）是因为 `screen_capturer` 的 `add_files` 没有列新文件 |
| 未覆盖 | 真机帧龄对比（需真实会话）、HDR/旋转、光标移动时仍走 CPU 回读 |

### 第十五轮（v15 → v16，整帧 BGRA→NV12 改成并行分带）

触发：审计第 ③ 项"`ARGBToNV12` 移出采集线程"最直接的做法要动线程模型，风险与收益不成比例；先把单帧转换本身并行化。

| 事项 | 结论 |
| --- | --- |
| 改动 | 新增 `apps/desktop/src/screen_capturer/nv12_convert.h/.cpp`：`ConvertBgraToNv12Parallel()` 按偶数行切带（最多 `min(hardware-1, 4)` 条、每条 ≥64 行），`Nv12ConvertThreadCount()` 留一个核给采集与编码；`ScreenCapturerDxgi::ConvertFrame()` 改走它 |
| 用例 | `nv12_convert_test`（21 条断言）：多带结果与单线程参考逐字节相同、行数不被带数整除、宽度不足一条带、stride 大于宽度、奇数高/空指针/零宽拒绝、线程数 1..4 |
| 结果 | `all 21 checks passed`；`xmake -y -j 12 crossdesk` → `build ok` 44.9 s |
| 实测（`nv12_convert_test.exe --bench`，本机 1920×1080 × 20 次） | 单线程 0.34 ms，4 线程 0.21 ms，**1.61×**；即省下约 0.13 ms/帧。原审计里"`ARGBToNV12` 2-4 ms 是采集段主要成本"的估计**被推翻**——单帧转换本来就只有 0.34 ms，真正的成本在回读 `Map` 与纹理上传上，这也是 E1-c（把光标帧留在 GPU）比并行转换更值钱的原因 |
| 未覆盖 | 每帧起线程的开销（上面的 0.21 ms 已含起线程，故净值仍为正但很薄）；内存带宽上限下的真实收益，需真实会话用 `Send egress frame age` 对比 |

### 第十六轮（v16 → v17，采集段分段计时）

触发：第十五轮的实测把"`ARGBToNV12` 是大头"推翻了，把嫌疑指向 `Map` 回读与纹理上传，但采集器此前只有一个合并的 `convert_avg_us`。

| 事项 | 结论 |
| --- | --- |
| 改动 | `ScreenCapturerDxgi` 在同一个 5 s 窗口里新增 `rotate_us_accum_`/`cursor_us_accum_`/`nv12_us_accum_`/`map_attempt_count_`/`map_miss_count_`，日志扩为 `convert_avg_us rotate_avg_us cursor_avg_us nv12_avg_us map_miss_percent` |
| 口径 | `convert_avg_us` 是整段 `ConvertFrame`（含 Map 失败重试后的成功那次）；三个分段是净耗时；`map_miss_percent` = `Map` 返回"仍在绘制"的次数 / 尝试次数，是回读等待的直接度量 |
| 构建 | `xmake -y -j 12 crossdesk` → `build ok` 54.7 s（先腾空被服务占用的 `crossdesk_session_helper.exe`） |
| 未覆盖 | 纹理解码上传段在 minirtc 内，需用 S0-B 的 `Send egress frame age` 减去采集段换算得到；字段要真实会话才有读数 |

### 第十七轮（v17 → v18，构建口径与上传段计时）

| 事项 | 结论 |
| --- | --- |
| 发现 | 默认 `USE_CUDA=false` ⇒ 本机 `minirtc` 不编译 `src/media/nvcodec/*.cpp`，默认走 WMF 编码；CI 发布构建 `--USE_CUDA=true`。此前 E1/S3 关于 NVENC 的结论只在发布口径成立 |
| 验证方式 | 本机改用 spike target（显式 `add_files` nvcodec 源）编译，`build ok` 2.1 s；主构建未改 `USE_CUDA`，避免替用户改构建配置 |
| 新增打点 | `NvEncoderD3D11::Upload` 的 `UpdateSubresource` 计时，5 s 一行 `NVENC upload: avg_us=… samples=…` |
| 未覆盖 | 只在 USE_CUDA=1 下存在；WMF 路径的上传发生在 Media Foundation 内部，不可打点，只能用帧龄差分 |

### 第十八轮（v18 → v19，日志读法）

| 事项 | 结论 |
| --- | --- |
| 新增 | `scripts/latency_report.ps1`：把六种打点行收成一段输出，按通道汇总帧龄并给出峰值；用合成日志验证过（两条通道、含截断告警、退出码 0） |
| 动机 | 打点散在五处，实测时要同时看"采集段 / 上传段 / 帧龄 / 等关键帧 / 重试档位"，手翻日志容易漏 |
| 未覆盖 | 脚本只读日志不做判定；`samples × 帧率` 的比值仍需人工对照 |

### 第十九轮（v19 → v20，GPU 路径的适用边界）

| 事项 | 结论 |
| --- | --- |
| 发现 | `gpu_frames_` 建在 `rotation_ == IDENTITY/UNSPECIFIED` 下（`screen_capturer_dxgi.cpp:343-352`），但**没有排除 HDR**；而 `DxgiNv12Frames` 里没有任何 HDR 处理（色彩空间写死 SDR），回读路径的 `HdrToneMapper` 才是 HDR 唯一实现 |
| 后果 | HDR 显示器 + NVIDIA（`USE_CUDA=1`）或 Intel 时，GPU 直通会把未做色调映射的桌面直接送编码器 ⇒ 颜色发白/过曝，且这条路径默认是开着的 |
| 修复 | 增加 `hdr_white_scale_ <= 0` 条件，HDR 一律回落到 CPU 路径并打 `DXGI: HDR output, capture stays on the CPU path`；HDR 开关切换经 `ReleaseDuplication()` 重建，无需额外状态 |
| 验证 | `xmake -y -j 12 crossdesk` → build ok 53.4s；无 HDR 屏可实测，逻辑为"条件收紧"，非 HDR 路径行为不变 |

### 第二十轮（v20 → v21，光标-only 帧的 GPU 重合成）

| 事项 | 结论 |
| --- | --- |
| 背景 | E1 最后一项"光标移动仍需 CPU 回读"：`deliver_cached` 在 `LastPresentTime == 0`（只有指针更新）时会把 `CleanDesktop()` 回读整帧，1080p 约 4-8 ms CPU，而移动光标是远程控制里最频繁的动作 |
| 做法 | `DxgiNv12Frames` 拆出 `BltFromSource(texture, plan, bitmap)`，新增 `Recomposite(plan, bitmap)`：不取新桌面副本，直接在 `source_` 上重画光标并重新 Blt；`Convert` 退化为"校验 + `CopyResource` + `BltFromSource`" |
| 效果 | 光标移动不再触发 `Map`/`ARGBToNV12`/memcpy；失败路径（合成器不可用、目标槽被占用）仍回落到原回读，行为向后兼容 |
| 验证 | `xmake -y -j 12 crossdesk` → build ok 53.3s；无 D3D 单测覆盖（需真实设备 + 视频处理器），真机行为待实测 |
| 前提 | 只在 `CROSSDESK_GPU_CURSOR=1` 且直通路径可用（未旋转、SDR、Intel 或 `USE_CUDA=1` 的 NVIDIA）时生效 |

### 第二十一轮（v21 → v22，首帧第一段打点）

| 事项 | 结论 |
| --- | --- |
| 动机 | S6 首帧只有"首帧时间 ↓"这一个数，且此前从未验证；无法区分是等关键帧、装配慢，还是编码/呈现慢 |
| 做法 | `RtpVideoReceiver` 记首个 RTP 包时刻（atomic，无锁热路径），第一帧交给解码器时打一次 `First frame: wire_to_frame=…ms size=… keyframe=…` |
| 覆盖范围 | 接收侧"线上到达 → 交给解码器"；发送侧用 S0-B 帧龄，解码/呈现用 `video_latency.h` 的 `received→presented` |
| 验证 | `minirtc` build ok 16.7s、`crossdesk` build ok 53.4s；无实机会话日志可比对 |
| 未覆盖 | 首帧的"编码器预热"开销（首个 IDR 的编码耗时）仍需在发送侧单独打点 |

### 第二十二轮（v22 → v23，发送侧首帧）

| 事项 | 结论 |
| --- | --- |
| 动机 | 上一轮只补了接收侧；首帧的另一半是"编码器冷启动"（首个 IDR 的编码耗时），这正是 S6 想优化却一直没有读数的一段 |
| 做法 | `StreamContext` 记首帧提交时刻，编码回调首次触发时打 `First frame: submit_to_encode=…ms keyframe=…` |
| 发现 | `EncodedFrame::EncodedTimestamp()` 在 Windows 编码器（NVENC/WMF）里从不赋值，只有 `android_media_codec.cpp` 会写 ⇒ 不能用帧时间戳差分，只能在回调里取时钟 |
| 验证 | `minirtc` build ok 15.9s；`crossdesk` 见下轮记录 |
| 未覆盖 | 首帧的"ICE/DTLS 建链"段仍无打点，只能靠会话日志时间戳差分 |

### 第二十三轮（v23 → v24，建链段打点）

| 事项 | 结论 |
| --- | --- |
| 动机 | 首帧账本四段里只剩"建链"没有读数；`first_packet_ms_` 只能给出"对端第一包何时到"，反推不出本端 ICE/DTLS 花了多久 |
| 做法 | 构造时 `link_began_ms_`，`UpdateNetworkAvaliablity(true)` 首次记 `ice_ready_ms_`，`OnDtlsHandshakeDone` 记 `dtls_ready_ms_`，传输首次可用时打 `Link setup: ice/dtls/total/relay` |
| 细节 | `dtls_ready_` 会在网络断开时被清零而 ICE 不会，所以只在该步首次为真时打点，重连不重复计数 |
| 未覆盖 | ICE candidate 收集与打洞的重试次数仍未记录；relay 与 direct 的建链耗时差异要靠 `relay=` 字段分组统计 |

### 第二十四轮（v24 → v25，读日志脚本覆盖首帧/建链）

| 事项 | 结论 |
| --- | --- |
| 动机 | 前三轮新增的 `Link setup`、`First frame` 两种行脚本不认，读首帧还得手翻日志 |
| 做法 | 两条新解析 + "== link setup =="、"== first frame ==" 两段输出；`-Channel` 不作用于这两种全局行 |
| 验证 | 合成日志跑通（ice=412/dtls=489/total=521/direct、warm-up 38ms、wire 96ms、size=18234）；空日志仍报 no samples |
| 未覆盖 | `NVENC upload` 段只在 CUDA 构建出现，脚本已认但本机日志里不会有 |

### 第二十五轮（v25 → v26，ICE 尝试计数）

| 事项 | 结论 |
| --- | --- |
| 动机 | `Link setup` 只给出"建链多久"，给不出"为什么退到 relay"；没有尝试次数就无法区分打洞失败与候选本来就少 |
| 做法 | `IceTransport` 加三个原子计数：`ice_check_attempts_`（状态回到 CONNECTING 的 recheck）、`selected_pair_changes_`（选中对变化）、`first_selected_pair_ms_`；`Selected ICE path` 行追加 `attempt=`/`since_start=`，首次可用时打 `ICE path usable: checks=… selected_pairs=…` |
| 踩坑 | 枚举名是 `NICE_COMPONENT_STATE_CONNECTING`（C2065 报错后确认），libnice 里没有 `CHECKING` |
| 验证 | `minirtc` ok 15.8s、`crossdesk` ok 53.6s；脚本用含 `checks=1 selected_pairs=2 relay` 的合成日志跑通 |
| 未覆盖 | 不记录具体候选对（foundation/优先级），只看得到"试了几轮"；relay 与 direct 的耗时差仍要按 `relay=` 分组统计 |

### 第二十六轮（v26 → v27，候选类型汇总）

| 事项 | 结论 |
| --- | --- |
| 动机 | 上一轮的"未覆盖"里写着看不到试了哪些候选；`relay=1` 但没有 srflx/relay 候选时，是"本端没给"还是"对端没给"分不清 |
| 做法 | `IceAgent::LogCandidateSummary(reason)` 用 `nice_agent_get_local_candidates`/`nice_agent_get_remote_candidates` 按类型计数（host/srflx/prflx/relay），在远端 gathering 完成时打一行；`g_slist_free_full(..., nice_candidate_free)` 释放 |
| 验证 | `minirtc` ok 23.9s；脚本用含候选行的合成日志跑通，输出 `candidates: local h2/s1/p0/r1 remote h1/s1/p0/r0` |
| 未覆盖 | 仍不记录每候选项的地址与优先级（只到类型级）；prflx 通常要等对端探测才出现，首次汇总多半是 0 |

### 第二十七轮（v27 → v28，代次铺满全帧）

| 事项 | 结论 |
| --- | --- |
| 动机 | 代次原来只打在关键帧上，后续 delta 没有代次，接收侧无法回答"这条 delta 属于我刚拿到的新 IDR 吗" |
| 做法 | 发送侧改成对每一帧调用 `SetRecoveryEpoch(enabled, recovery_epoch_)`（代次本身仍只在关键帧自增）；接收侧新增 `ObserveRecoveryEpoch`，帧放行时若代次变化打一行 |
| 为什么先不放行 | 放行要能确认"该代次的 IDR 已进参考链"，接收侧看不到解码器状态；先收集证据（新 IDR 到不到、迟到多少），再决定放行规则 |
| 验证 | `minirtc` ok 16.9s；`minirtc_recovery_epoch_test` 23 条断言仍全 PASS（packetizer 本来就与关键帧无关，这次只是把发送侧的 `&& is_key_frame` 去掉）；脚本用合成日志跑通 `changes=2` |
| 未覆盖 | 代次切换没有时间戳，算不出"放弃到新 IDR 之间隔了多久"；需要再补一个时刻再谈 P95 |

### 第二十八轮（v28 → v29，代次切换计时）

| 事项 | 结论 |
| --- | --- |
| 动机 | 上一轮只证明"代次会变"，算不出"放弃到新 IDR 之间隔了多久" |
| 做法 | `ObserveRecoveryEpoch` 增加 `waited_ms` 参数：放行前从 `awaiting_started_ms_` 取差值（不在等待时为 -1）；日志追加该字段。脚本正则做成可选，对 ≥0 的样本求 `avg_wait_ms` |
| 为什么放行前取 | `RecordAwaitingKeyframeCleared` 会把 `awaiting_started_ms_` 置 -1，取早了才是有效值 |
| 验证 | `minirtc` ok 16.4s；合成日志（250/110/无等待三条）→ `changes=3 avg_wait_ms=180`，与手算一致 |
| 未覆盖 | 只有"平均"，没有 P95；要出 P95 得让接收侧保留一个环形缓冲（下一步） |

### 第二十九轮（v29 → v30，等关键帧的 P95）

| 事项 | 结论 |
| --- | --- |
| 动机 | 分桶只说明"落在哪个区间"，S1 验收要的是 P95 这个点 |
| 做法 | 接收侧加 64 样本环形缓冲 `awaiting_recent_`，每 10 s 的日志后追加 `Awaiting keyframe window: p50_ms p95_ms`（只在打日志时排序计算） |
| 样本量取舍 | 64 条 ≈ 10 分钟会话里足够便宜，窗口满后覆盖最旧，不随会话增长 |
| 验证 | `minirtc` ok 16.3s；合成日志两行 → `p50_ms=140 p95_ms=880` 正确解析打印 |
| 未覆盖 | 覆盖式窗口会丢掉跨窗口的长尾；脚本按行取最后一次 |

### 第三十轮（v30 → v31，E1 第 ④ 项收口）

| 事项 | 结论 |
| --- | --- |
| 动机 | `intel_demand_->PrefersCpu()` 只得出"应保留"，但留着一条不知是否生效的分支等于给未来埋雷 |
| 语义 | `PrefersCpu()` = `encoders_ == 0 && retry_after_ != 0`，即"编码器已停 + 2 秒内有人请求过 CPU 帧"（`DxgiNv12Frame::Readback` 失败时 `RequestCpuFrames()`） |
| 实现 | `driver_cpu_requests_` 在 `need_cpu` 为真处累加，随 5 秒一行的 `DXGI capture path` 打印 `driver_cpu=`，归零时清零 |
| 判读 | 非零 = 回退仍在真实触发，必须留；长期为零 = 可安全删除 |
| 验证 | `crossdesk` ok 57.1s；合成日志 → `driver_cpu=3 (encoder asked for CPU frames)` |

### 第三十一轮（v31 → v32，S5 实验手册与两个脚本）

| 事项 | 结论 |
| --- | --- |
| 动机 | S5（profile 参数包 + 码率/画质）需要外部实验，先把"怎么跑、谁当发送端、读哪份日志"固化成手册，否则每轮数字不可比 |
| 方向 | 本机当被控端（发送侧参数与打点都在这里），另一台机当控制端；LAN 直连由 `ConfigCenter::IsIpDirectEnabled()` 门控 |
| 新增 | `scripts/s5_runbook.md`（内容/网络/矩阵/坑）、`scripts/s5_capture.ps1`（按 profile 拉进程、按文件偏移切片日志、调 `latency_report`）、`scripts/s5_quality.ps1`（分段 PSNR/SSIM，缺 ffmpeg 时明确报错） |
| 实跑发现 | 应用日志在 `%LOCALAPPDATA%\CrossDesk\logs\crossdesk.log`，仓库 `logs\` 是别的进程的副本；旋钮只在启动时读一次，已有实例在跑时新进程不写自己的日志，故脚本检测到实例直接拒绝 |
| 验证 | 两个脚本 AST 解析 OK；`-DryRun` 正确展开三套 profile 与 `-Env` 覆盖；单实例守卫按预期拒绝（pid 10600） |
| 未覆盖 | 没有真实两端联调过，PSNR 只在合成日志上验过正则；`-Segments` 的分段边界按固定时长切，不对齐内容切换点 |
