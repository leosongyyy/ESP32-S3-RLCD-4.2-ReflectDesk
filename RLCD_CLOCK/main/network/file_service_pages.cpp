// 组装文件服务管理页（贴纸风格，视觉基座 portal_style_assets.h）。
#include "file_service_pages.h"

#include "file_service_ui_assets.h"
#include "portal_style_assets.h"
#include "scoped_heap_buffer.h"
#include "wifi_portal_pages.h"

#include "esp_log.h"

#include <stdio.h>

namespace {
constexpr char TAG[] = "file_service_pages";

// CSS（共享基座 ~7KB）+ 脚本（~13KB，含上传进度与字体转换）+ 骨架（~3KB），36KB 有余。
constexpr size_t kFilePageHtmlSize = 36864;
constexpr const char *kFileHtmlHeadPrefix =
    "<!doctype html><html lang='zh-CN'><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>";

esp_err_t send_plain_error(httpd_req_t *req)
{
    httpd_resp_set_status(req, "500 Internal Server Error");
    return httpd_resp_sendstr(req, "内存不足，请稍后重试");
}
} // namespace

esp_err_t send_file_service_page(httpd_req_t *req)
{
    ScopedHeapBuffer<char> html(kFilePageHtmlSize,
                                HeapBufferInit::kZeroed,
                                HeapBufferStorage::kPsramRequired);
    if (!html) {
        return send_plain_error(req);
    }
    char *buf = html.data();
    const size_t cap = html.size();
    html_append(buf, cap,
                "%s<title>TF 卡文件服务</title><style>%s</style></head><body>",
                kFileHtmlHeadPrefix,
                portal_style::kStickerCss);
    html_append(buf, cap, "%s", file_service_ui::kFileBodyHtml);
    html_append(buf, cap,
                "<script>%s</script><script>load();</script></body></html>",
                file_service_ui::kFileScript);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, buf, HTTPD_RESP_USE_STRLEN);
}
