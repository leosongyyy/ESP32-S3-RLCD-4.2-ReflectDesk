// 新闻数据层声明：从 rebang.today 拉取 综合/科技/新闻/财经 四个分类的
// 今日前 10 条（标题/来源/热度），另从 manmanbuy.com 拉取购物（数码好价）
// 前 40 个产品（标题/渠道/价格）。解析 SSR HTML，落 TF 卡缓存，
// 断网时回读缓存。UI 通过快照接口取数，后台同步任务负责拉取与解析。
// 注意：购物栏暂时禁用（kNewsDealsEnabled=false），见下方常量注释。
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

// 购物(DEALS/manmanbuy)栏暂时禁用：改回 true 即可整体恢复（UI 页签、
// 同步抓取、manmanbuy 数据源一并回来）。禁用时 parse_deals 等解析代码
// 仍保留在 news_store.cpp 中，缓存文件 news_deals.txt 也不删除。
constexpr bool kNewsDealsEnabled = false;
// 当前生效的分类数：综合 / 科技 / 新闻 / 财经（购物仅当 kNewsDealsEnabled）。
constexpr int kNewsCategoryCount = kNewsDealsEnabled ? 5 : 4;
// 内部数组槽位数（kSpecs/kTabs 占位，含禁用的购物栏，恒为 5）。
constexpr int kNewsCategorySlotCount =
    kNewsCategoryCount + (kNewsDealsEnabled ? 0 : 1);
constexpr int kNewsItemsPerCategory = 10;   // rebang 各分类取前 10 条
constexpr int kNewsDealsItems = 40;         // 购物（smzdm 数码精选）取前 40 条
constexpr size_t kNewsTitleMax = 160;       // UTF-8 字节（约 53 个汉字）
constexpr size_t kNewsIntroMax = 512;       // 摘要（约 170 个汉字，弹窗展示）
constexpr size_t kNewsSourceMax = 32;
constexpr size_t kNewsHeatMax = 24;

// 摘要不进快照结构：存放在数据层独立的 PSRAM 摘要池（每分类 10 条 ×512B，
// 共约 25KB），UI 弹窗打开时按需取当前一条（news_item_intro）。
// 快照 NewsCategory 约 9KB（40 条容量），UI/输入任务侧的快照缓冲都放在
// EXT_RAM_BSS（PSRAM BSS），不从栈上拷贝。
struct NewsItem {
    char title[kNewsTitleMax];
    char source[kNewsSourceMax];  // rebang=来源站点，购物=渠道（京东/天猫精选…）
    char heat[kNewsHeatMax];      // rebang=「65.6万热度」，购物=「¥599」
    float heat_value;             // 解析出的数值（热度万数 / 价格），无数字为 0
    uint16_t intro_len;           // 摘要字节数（0 = 无摘要，购物条目恒为 0）
};

struct NewsCategory {
    // 数组按购物栏 40 条容量；rebang 四栏 count 仍为 10。
    NewsItem items[kNewsDealsItems];
    int count;
    char sync_time[8];            // 「HH:MM」，空串表示从未同步成功
};

// 进入新闻页时调用（幂等）：首次加载 TF 卡缓存；本机还没同步过且
// WiFi 在线时启动一次后台同步。非阻塞，立即返回。
void news_store_prepare();

// 手动刷新（A 键 / BOOT 单击）。在线且没在同步时启动后台任务。
bool news_request_refresh();

// 进游戏时调用，中止后台同步让出资源。
void news_request_abort();

// 后台同步是否正在进行。
bool news_sync_in_progress();

// 数据版本号：任何分类的数据变化（含首次缓存加载）都会递增。
// UI 用它判脏，决定是否重画内容区。
uint32_t news_store_version();

// 取某个分类的快照（互斥保护下的整份拷贝）。
// index 0=综合 1=科技 2=新闻 3=财经 4=购物。
// 返回 false 表示 index 越界或还没初始化。
bool news_category_snapshot(int index, NewsCategory *out);

// 按需取单条新闻的摘要（弹窗用，不随快照走）。category/index 越界或
// 该条无摘要返回 false。out 需容纳 kNewsIntroMax 字节以内。
bool news_item_intro(int category, int index, char *out, size_t cap);

// 同步状态一行文案（供状态行绘制）：如「正在同步 2/4」「09:40」「--」。
void news_sync_status_text(char *out, size_t cap);
