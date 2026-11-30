// 声明文件服务的启停请求与跨任务状态查询接口。
//
// 文件服务是 STA 模式下监听 80 端口的临时 HTTP 服务器，用浏览器管理
// TF 卡内容（新建文件夹、上传、删除、重命名、下载）。与配网门户共用
// 「设置页触发、弹窗提示、长按 KEY 退出」的交互模型，但跑在局域网地址上，
// 不起热点、不做强制门户。
//
// 起停都由网络任务代劳：UI 只置请求标志，避免在错误上下文碰射频和 httpd。
#pragma once

#include <stddef.h>

// UI / 输入任务侧
bool request_file_service_start();
bool request_file_service_stop();
bool file_service_active_load();
// 「已请求或已激活」。请求刚置位、网络任务还没来得及起 httpd 时也算，
// 弹窗和按键拦截都以它为准，否则等待联网期间屏幕上什么反馈都没有。
bool file_service_engaged_load();
// 服务活着且拿到 STA IP 时返回 "http://a.b.c.d/"，否则 false。
bool file_service_url_snapshot(char *out, size_t bytes);

// 配网门户要独占 80 端口与射频，启动配网前同步停掉文件服务（仅网络任务调用）。
void stop_file_service_if_active();

// 网络任务侧
enum class FileServiceStartResult {
    kNoRequest = 0,
    kStarted,
    kRetryPending,
};

FileServiceStartResult service_file_service_start_request();
// 返回 true 表示停止请求已结算（成功或无需处理）；false 继续重试。
bool service_file_service_stop_request();
