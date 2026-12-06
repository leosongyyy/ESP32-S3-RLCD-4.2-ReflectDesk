// 声明提醒编排调用的音频生命周期内部接口，不作为业务公共 API。
#pragma once

#include <cstdint>

class CodecPort;

bool audio_try_mark_playing();
void audio_clear_playing();
CodecPort *audio_prepare_codec_for_playback();
void audio_finish_playback();
void park_unused_audio_peripherals();
// 上一次 audio_prepare_codec_for_playback() 失败的具体环节：
// "PM"（电源锁拿不到）/ "INIT"（codec 初始化失败）/ ""（没失败）。
const char *audio_prepare_failure_reason();

// 长期占用播放门的模块（后台音乐）注册的「让位」回调。
// 闹钟、整点报时、番茄完成音、游戏音频都是短促且优先级更高的音源，
// 抢播放门前先调 audio_yield_background_playback()，让后台音乐收尾归还
// codec —— 否则它们会因为门被占而静音，或者和音乐同时写同一个 CodecPort。
using AudioBackgroundYieldFn = bool (*)(uint32_t timeout_ms);

void audio_set_background_yield(AudioBackgroundYieldFn fn);

// 请后台播放让位，返回 true 表示通道已空闲（没有注册回调也返回 true）。
bool audio_yield_background_playback(uint32_t timeout_ms);
