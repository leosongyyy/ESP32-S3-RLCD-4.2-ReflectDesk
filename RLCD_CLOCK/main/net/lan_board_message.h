// LAN 快照（mode 2）里的文字快照，供 AI 页渲染。
//
// 写方只有 LAN 服务任务，读方只有 UI 任务；用互斥量保护一份结构 + 原子版本号，
// 读方拿到的是值拷贝，不持有内部引用，避免跨任务生命周期问题。
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct LanBoardMessage {
    char source[40];         // 快照 source（agent id）
    char title[192];         // AI 回复标题，只从 speech 取（displayTitle|sessionName|title|agent）
    char session_title[192]; // 项目标题：status.sessionTitle → status.title → speech.sessionTitle
    char body[512];          // displayContent
    char user_text[384];     // 用户原话。语音通道 kind 9 CAPTION（字幕）接入后由它填充，
                             // 当前协议没有承载用户原话的字段，本轮恒为空。
    char state[32];          // status.state
    char status_text[96];    // status.statusText
    uint32_t version;
};

// 发布一帧新快照（版号自增）。message 为 nullptr 表示清空。
void lan_board_message_publish(const LanBoardMessage *message);

// 当前快照的值拷贝。
LanBoardMessage lan_board_message_snapshot();

// 只取 state（UI 任务判「active -> done」提示音用，不必为整个结构再拷一份）。
bool lan_board_message_state(char *dst, size_t capacity);

// 快照版号：每次发布 +1，UI 据此判脏。
uint32_t lan_board_message_version();

void lan_board_message_clear();
