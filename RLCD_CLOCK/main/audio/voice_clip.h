// 语音片段播放：把 Agent 的「常见回复」预生成成 PCM 放到 TF 卡，
// 收到触发时按标签随机挑一条播出来。
//
// 为什么不是实时 TTS：实时链路要在设备上边收边解码再播，任一步时序抖动
// 就整段静音；而「嗯，好的」「我查一下」这类回话内容固定，提前合成好
// 放卡上，触发到出声只有本地读盘的开销，也不需要任何音频流协议。
//
// 卡上布局：/sdcard/voice/<tag>/<任意名>.pcm
//   <tag>  只允许小写字母、数字、下划线、连字符，见 kTagMaxBytes
//   .pcm   s16le 单声道 16000 Hz 裸流（与火山 TTS 默认输出一致，省一次重采样）
// 找不到对应 tag 时回退 /sdcard/voice/default。
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// 触发一条语音片段（异步，立即返回）。
// tag 为 NULL 或空串时用 "default"。已有片段在播或正在准备时返回 false，
// 即同一时刻只允许一条，避免两条语音互相打断。
bool voice_clip_play(const char *tag);

// /sdcard/voice/<tag> 下可用片段数量，0 表示没装或没挂卡。
int voice_clip_available(const char *tag);

// 是否正有一条片段在播/在准备。
bool voice_clip_busy(void);

// 上一次失败原因，"" 表示没失败。
// NOSD（卡没挂上）/ NOTAG（目录空）/ OPEN / SPK（扬声器打不开）/ PM / INIT / WRITE
const char *voice_clip_last_error(void);

#ifdef __cplusplus
}
#endif
