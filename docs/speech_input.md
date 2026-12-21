# 语音输入基础模块

2026-12-18 开始迁移到 WPS 实时语音识别，场景标识 `wps_training`。现有腾讯云适配、请求签名、凭据配置及旧联调程序退出构建并移除。公开客户端提供流式接口及可选网络后端接入点。授权工作区已实现原生网络适配并通过本地协议测试。2026-12-21 在已登录 WPS 账号的浏览器会话下完成真实网关验证：`wps_training` 场景无需额外申请，START 被接受；8.79 秒合成语音得到完整最终文本，STOP 确认约 125 ms；随后用已接入的 USB 麦克风完成真实 `SpeechRuntime` 联调，验证预览更新、松开后最终文本及自动输入。会话仍必须带 WPS 登录 Cookie（如 `wps_sid`、`kso_sid`），无凭据返回 401 UserNotLogin；正式安装与账号登录入口尚未验收，不应视为可发布的语音识别版本。

## 接口与模块

- `include/coral/speech/streaming_recognizer.h`：流式会话、音频帧与转写事件契约，单次会话用 `TranscriptAccumulator` 合并临时及最终结果。
- `modules/speech/streaming_recognizer.cpp`：校验 PCM 帧、UTF-8、句子数量及累计文字大小；临时句子按编号替换，已结束句子的迟到临时更新不覆盖最终结果。
- `platform/windows/speech/`：Windows 音频采集、实时预览、快捷键与文字写入。见 [Windows 语音输入](speech_windows.md)。

选择 16 kHz 单声道 16 位 PCM，每帧通常为 100 ms，末帧允许不足 100 ms；本地录音上限 60 秒。流式采集不保留整段音频，麦克风检测仍仅在内存中记录，均不落盘。

网络后端应异步建立连接、限时等待 START 确认后发送有限队列中的 PCM，处理服务端最终句子及结束确认；断线、超时、取消或语句未完成不得自动提交部分转写或重放音频。接口不包含任何供应商凭据，真实鉴权由授权后端实现；公开默认构建不开启监听。

## 可选授权后端

Windows 构建可使用 `-DCORAL_SPEECH_PROVIDER_DIR=<授权供应商源码目录>` 显式引入实现 `coral_external_speech_provider` 目标的供应商。该目标实现 `platform/windows/speech/speech_provider.h` 中的状态查询和会话工厂，未配置时编译空实现。供应商不应把内部 SDK 源码、私有协议材料或账号凭据提交至本公开仓库。STOP 确认本身不等价于最终一句转写完成，适配层须等待独立的完成信号。

## 离线构建与验证

```powershell
cmake -S modules/speech -B build-speech -DBUILD_TESTING=ON
cmake --build build-speech --config Release
ctest --test-dir build-speech -C Release --output-on-failure
```

独立 C++17 模块不依赖 Windows SDK 或网络；端到端联网、实机麦克风、安装和发布须分别验收。
