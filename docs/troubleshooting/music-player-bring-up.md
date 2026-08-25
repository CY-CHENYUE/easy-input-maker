# 音乐模式实板排障与避坑说明

本文记录 EasyInput V2.0 音乐模式从“能构建”到“实板稳定播放”的关键问题、最终修复和验证方法。它只保留可公开复现的信息，不包含设备唯一标识、本机串口、原始串口日志或本地音频路径。

## 最终结果

- 双击旋钮进入音乐模式并播放嵌入的 Ogg Opus 歌曲；
- 单击旋钮暂停或继续，按键切换歌曲；
- 左旋每档降低 5% 音量，右旋每档提高 5%；
- 播放时显示音频反应灯效；
- 进入、播放和退出音乐模式不会触发设备重启；
- 宿主测试 63/63 通过，ESP-IDF 5.5.5 构建通过，实板播放和音量方向验证通过。

“测试通过”“固件构建通过”“Flash 写入并校验通过”和“实板功能正常”是四类不同证据，不能互相替代。

## 现象与定位线索

排障过程中出现过以下现象：

| 实板现象 | 对应阶段或高概率原因 |
| --- | --- |
| 双击后无声、红灯、随后重启 | 解码任务栈或内存域不满足要求，worker 在首次解码附近异常退出 |
| 白灯后转红并重启 | worker 已启动，但进入解码后失败；只看启动成功不能证明产生了 PCM |
| 紫白交替、无声 | 开机提示音仍在 Draining，音乐尚未取得 I2S1 |
| 黄灯 | 音频仲裁所有权仍在交接 |
| 橙灯 | 原扬声器 worker 正在关闭 |
| 白灯 | 音乐 worker 或 I2S 初始化仍在等待 |
| 青灯 | I2S1 仍被其他 owner 占用 |
| 绿灯 | I2S 已启用，但尚未得到非零 PCM RMS |
| 红灯 | 解码、内存分配或输入流错误 |
| 蓝灯 | I2S 配置、启用或写入错误 |
| 正常多彩动态灯效 | 已成功产生 PCM，播放链路健康 |

这些颜色是诊断入口，不是根因结论。最终仍应结合 worker 生命周期、解码错误和 I2S 所有权逐层排查。

## 根因一：开机声音和音乐争用同一个 I2S 通道

`SpeakerOutput` 与 `MusicPlayer` 都使用 I2S1。双击进入音乐模式时，开机提示音可能仍在播放或收尾；如果音乐播放器立即创建 I2S 通道，就会得到“无可用通道”或长期等待。

最终做法：

1. 进入音乐模式后先请求 `SpeakerOutput` 停止；
2. 等待音频电源和仲裁所有权完成交接；
3. 等到 `speaker.shutdown_complete()` 后，再创建音乐 worker；
4. 音乐 worker 在首次 `Play` 时惰性打开 I2S，避免把某一个主循环时刻当成硬前提；
5. 原扬声器取消超过 500 ms 仍未产生终态时，强制将其 worker 静止并完成受控清理，避免 I2S1 永久被占用。

### 避坑

- 不要在双击处理函数中用循环反复调用 `speaker.poll(false)` 强行等待。它会把正常播放路径变成取消路径，可能截断开机提示音并产生可闻噪声。
- 不要在 `begin()` 中立即占用 I2S。进入音乐模式和原 owner 完全释放之间存在合法的异步窗口。
- 不要只判断 `speaker.busy()`；worker、decoder、I2S 和仲裁租约全部释放后，才算可交接。

## 根因二：Opus 解码 worker 的栈与内存域不足

最初的音乐 worker 栈只有 6 KB。ESP32-S3 上的 Opus 解码路径在首次解码时需要明显更大的栈，表现为灯效还能运行，但歌曲无声，严重时设备重启。

最终做法：

- worker 栈增至 20 KB；
- 使用 `xTaskCreateWithCaps()` 把这段大栈明确放入 8 MB PSRAM；
- 启用 `CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM=y`；
- Ogg packet buffer 和 PCM buffer 优先分配到 PSRAM，内部 SRAM 作为回退；
- I2S DMA、协议状态和延迟敏感对象仍保留在内部 SRAM。

### 避坑

- 只增大栈、不指定内存域，会进一步挤压内部 SRAM，可能把“栈溢出”变成“分配失败”。
- `CONFIG_SPIRAM_USE_CAPS_ALLOC` 不会自动把普通任务栈迁到 PSRAM；必须显式使用带 capabilities 的任务创建 API。
- 创建方式和销毁方式必须配对：`xTaskCreateWithCaps()` 对应 `vTaskDeleteWithCaps()`，不能混用普通 `vTaskDelete()`。

## 根因三：worker 退出和资源回收必须有明确握手

主任务不能在 worker 仍可能执行解码或访问 I2S 时删除任务、decoder 或通道。最终实现由 worker 在关闭 decoder/I2S 后发布 `worker_exited_`，随后进入静止状态；owner 观察到退出标志后再执行 `vTaskDeleteWithCaps()`。

### 避坑

- “已发送 Stop 命令”不等于“worker 已退出”。
- 不要由两个上下文同时删除 I2S 或 decoder；worker 负责停止使用，owner 负责最终删除。
- 解码连续失败时必须有退避。本实现每次失败等待 20 ms，避免坏歌曲导致主循环饥饿和任务看门狗复位。

## 根因四：不要把 Ogg 容器直接当作 Opus 帧

最终解码链路先由 `OggPacketReader` 解析页面、lacing 和 packet 边界，跳过 `OpusHead` / `OpusTags`，再把完整 Opus packet 交给 `esp_opus_dec_decode()`。解码输出固定为 48 kHz、单声道、16 bit，20 ms 帧；PCM 和 I2S 配置必须一致。

### 避坑

- Ogg 是容器，单个 Ogg page 不一定等于单个 Opus packet。
- 必须处理跨页 packet、EOS 和输出缓冲区扩容。
- 输入歌曲应预先验证为单声道 Ogg Opus，并检查每个 packet 的帧长；不能以“FFmpeg 转码成功”代替固件侧格式验证。

## 根因五：物理旋转方向与共享事件名相反

当前板上物理右旋在共享输入层表现为 `EncoderLeft`，物理左旋表现为 `EncoderRight`。如果音乐模式直接按事件名计算音量，就会出现左旋增大、右旋减小。

最终只在音乐模式入口做映射：

```cpp
const auto direction =
    event.input == ai_keyboard::InputId::EncoderRight ? -1 : 1;
```

`MusicModeController` 仍保持清晰的领域语义：`-1` 表示音量减小，`+1` 表示音量增大。

### 避坑

- 不要为了修音乐音量去修改全局 `kEncoderDirectionMultiplier`。全局反转会同时改变滚轮、光标移动和文字选择方向。
- 物理方向必须做实板验证；仅凭 `EncoderLeft` / `EncoderRight` 命名不能推断旋钮的机械方向。

## 双击手势的时序注意事项

第一次释放后不能立即派发单击，否则双击会先触发普通功能。实现会在 500 ms 窗口内等待第二次按压：

- 第二次按压和释放发生在窗口内：派发双击；
- 窗口超时：降级派发单击；
- 第二次按压持续达到 3 秒：长按配置优先，不派发双击；
- 双击等待期限必须加入主循环的下一唤醒时间，不能依赖高频忙轮询。

## 推荐验证顺序

1. 运行全部宿主测试，覆盖双击状态机、音乐模式状态机、Ogg packet 解析、灯效数学和源码契约；
2. 使用 ESP-IDF 5.5.5 构建，确认应用镜像没有超过 3 MB App 分区；
3. 烧录前只读识别目标设备，烧录后对 bootloader、partition table 和 app 分区做独立摘要校验；
4. 等待设备正常启动后双击进入音乐模式；
5. 确认有音乐、正常动态灯效且设备不重启；
6. 左右各旋转数档，确认左减右增；
7. 测试暂停/继续、切歌、退出音乐模式和再次进入；
8. 冷启动后立即双击一次，专门验证开机提示音与音乐的 I2S 交接。

## 发布与容量注意事项

- 三首歌曲通过 `EMBED_FILES` 编译进 factory 应用镜像，替换歌曲必须重新构建和烧录；
- 当前应用镜像已接近 3 MB 分区上限，替换音频后必须重新检查镜像大小；
- 音频文件只有在权属和再发布许可明确时才能提交到公开仓库；个人本地可播放不等于可以公开分发；
- 构建目录、固件二进制、map、日志、设备标识和本机路径不得提交。

## 相关代码

- `features/music_player/`：Ogg packet 解析、Opus 解码、连续播放、音量和灯效；
- `components/keyboard/src/encoder_press_gesture.cpp`：单击、双击和长按状态机；
- `main/app_main.cpp`：音乐模式事件拦截、音频 owner 交接和诊断灯；
- `main/platform/speaker_output.cpp`：原扬声器取消与受控清理；
- `host_test/`：宿主回归与源码契约。
