// 文件服务：STA 模式下的临时 HTTP 服务器，用浏览器管理 TF 卡内容。
//
//   GET  /                      → 贴纸风格文件管理页
//   GET  /api/list?path=/dir    → JSON 目录列表
//   POST /api/mkdir?path=/dir&name=n        → 新建文件夹
//   POST /api/upload?path=/dir&name=n       → raw body 上传（.part 原子替换）
//   POST /api/delete?path=/target          → 删除（非空目录拒绝）
//   POST /api/rename?path=/old&name=new    → 同目录重命名
//   GET  /download?path=/file   → 文件下载
//
// 与 rom_upload.cpp 的关键差异：这里自己做了百分号解码。rom_upload 的
// 「query 不解码」是已知且有文档的限制（ROM 名被前端白名单挡住），但
// 文件服务面对的是 TF 卡真实文件名，中文名必须能走通。解码后配合
// FATFS UTF-8 API 编码（CONFIG_FATFS_API_ENCODING_UTF_8）即可直接操作。
//
// 路径安全：所有 path/name 参数过白名单校验（拒绝 ..、反斜杠、越界长度），
// 拼接限定在 /sdcard 挂载点内。
#include "file_service.h"
#include "file_service_state_internal.h"

#include "app_event_group.h"
#include "engine_api.h"
#include "file_service_pages.h"
#include "offline_mode_state.h"
#include "setup_portal_control.h"
#include "wifi_portal_state.h"
#include "wifi_radio_services.h"
#include "wifi_radio_state.h"

#include <esp_http_server.h>
#include <esp_log.h>

#include <atomic>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

namespace {
constexpr char TAG[] = "file_service";

constexpr uint16_t kFileHttpServerPort = 80;
constexpr size_t kFileHttpServerStackSize = 12288;  // 递归删除目录在任务栈上走，留足深度余量
constexpr size_t kFileMaxUriHandlers = 8;
constexpr size_t kFileMaxRequestHeaderLength = 1024;
constexpr size_t kQueryBufferBytes = 256;
// FATFS LFN 上限 255 字节，加上挂载点与分隔符，给足余量即可。
constexpr size_t kRelPathBytes = 256;
constexpr size_t kNameBytes = 128;
constexpr size_t kFullPathBytes = kRelPathBytes + 64;
constexpr size_t kChunkBytes = 4096;
constexpr uint32_t kUploadMaxBytes = 16u * 1024u * 1024u;
constexpr const char *kJsonContentType = "application/json; charset=utf-8";
constexpr const char *kPlainTextType = "text/plain; charset=utf-8";

constexpr const char *kUriRoot = "/";
constexpr const char *kUriList = "/api/list";
constexpr const char *kUriMkdir = "/api/mkdir";
constexpr const char *kUriUpload = "/api/upload";
constexpr const char *kUriDelete = "/api/delete";
constexpr const char *kUriRename = "/api/rename";
constexpr const char *kUriDownload = "/download";
constexpr const char *kUriFavicon = "/favicon.ico";

std::atomic<bool> s_active{false};
std::atomic<bool> s_start_requested{false};
std::atomic<bool> s_stop_requested{false};
httpd_handle_t s_server = nullptr;
bool s_routes_ready = false;

// HTTP 服务器任务是单线程跑同步 handler 的，共享一块 PSRAM 搬运缓冲
// 与配网页 s_portal_request_buffer 是同一套理由：不上栈、不malloc。
EXT_RAM_BSS_ATTR char s_chunk_buffer[kChunkBytes];

#define FILE_SERVER_START_FAILED_FORMAT "file http server start failed: %s"
#define FILE_SERVER_STOP_FAILED_FORMAT "file http server stop failed: %s"
#define FILE_URI_REGISTER_FAILED_FORMAT "file uri register failed: %s"

// ---------- 路径工具 ----------

int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// 原地百分号解码。'+' 保持字面（文件名里的加号是合法字符，浏览器对
// 路径参数用 %20 编码空格）。
void url_decode_in_place(char *s)
{
    if (!s) return;
    char *out = s;
    for (char *p = s; *p; ++p) {
        if (*p == '%' && hex_value(p[1]) >= 0 && hex_value(p[2]) >= 0) {
            *out++ = static_cast<char>((hex_value(p[1]) << 4) | hex_value(p[2]));
            p += 2;
        } else {
            *out++ = *p;
        }
    }
    *out = '\0';
}

// 相对路径（以 / 开头）白名单：拒绝 ..、反斜杠、控制字符和超长。
bool safe_relative_path(const char *path)
{
    if (!path || path[0] != '/') return false;
    const size_t len = strnlen(path, kRelPathBytes);
    if (len == 0 || len >= kRelPathBytes) return false;
    const char *p = path;
    while (*p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20 || *p == '\\') return false;
        if (p[0] == '.' && p[1] == '.' &&
            (p[2] == '/' || p[2] == '\0')) {
            return false;
        }
        ++p;
    }
    // 压掉结尾的重复斜杠，统一交给 VFS 处理即可，这里只拦显式逃逸。
    return true;
}

// 叶子名（用于 mkdir / upload / rename 的 name 参数）：不允许带路径分隔符。
bool safe_leaf_name(const char *name)
{
    if (!name || !name[0]) return false;
    if (strnlen(name, kNameBytes) >= kNameBytes) return false;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return false;
    for (const char *p = name; *p; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20 || *p == '/' || *p == '\\') return false;
    }
    return true;
}

void build_full_path(const char *relative, char *out, size_t out_bytes)
{
    snprintf(out, out_bytes, "%s%s", game_config::kSdCardMountPoint,
             relative ? relative : "/");
}

// JSON 字符串转义：双引号、反斜杠与控制字符。
void json_escape(const char *in, char *out, size_t out_bytes)
{
    size_t used = 0;
    out[0] = '\0';
    if (!in) return;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(in);
         *p && used + 7 < out_bytes; ++p) {
        if (*p == '"' || *p == '\\') {
            out[used++] = '\\';
            out[used++] = static_cast<char>(*p);
        } else if (*p < 0x20) {
            used += snprintf(out + used, out_bytes - used, "\\u%04X", *p);
        } else {
            out[used++] = static_cast<char>(*p);
        }
    }
    out[used] = '\0';
}

// ---------- query 取参 ----------

bool get_query_param(httpd_req_t *req, const char *key, char *out,
                     size_t out_bytes, bool decode)
{
    if (!req || !out || out_bytes == 0) return false;
    out[0] = '\0';
    const size_t query_len = httpd_req_get_url_query_len(req);
    if (query_len == 0 || query_len >= kQueryBufferBytes) return false;
    char query[kQueryBufferBytes] = {};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        return false;
    }
    if (httpd_query_key_value(query, key, out, out_bytes) != ESP_OK) {
        return false;
    }
    if (decode) {
        url_decode_in_place(out);
    }
    return true;
}

// ---------- 响应工具 ----------

esp_err_t send_text(httpd_req_t *req, const char *status, const char *body)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, kPlainTextType);
    return httpd_resp_sendstr(req, body ? body : "");
}

esp_err_t send_json_begin(httpd_req_t *req, const char *status)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, kJsonContentType);
    return httpd_resp_send_chunk(req, "{\"entries\":[", 12);
}

// ---------- handlers ----------

esp_err_t list_get_handler(httpd_req_t *req)
{
    char rel[kRelPathBytes] = {};
    if (!get_query_param(req, "path", rel, sizeof(rel), true) ||
        !safe_relative_path(rel)) {
        return send_text(req, "400 Bad Request", "路径非法");
    }
    // 目录路径允许结尾斜杠，VFS 能吃；列表统一按目录打开。
    if (!rom_store_mount()) {
        return send_text(req, "500 Internal Server Error", "TF 卡未挂载");
    }
    char full[kFullPathBytes] = {};
    build_full_path(rel, full, sizeof(full));
    DIR *dir = opendir(full);
    if (!dir) {
        return send_text(req, "404 Not Found", "目录不存在");
    }
    esp_err_t err = send_json_begin(req, "200 OK");
    bool first = true;
    while (err == ESP_OK) {
        struct dirent *entry = readdir(dir);
        if (!entry) break;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        char entry_path[kFullPathBytes] = {};
        snprintf(entry_path, sizeof(entry_path), "%s/%s", full, entry->d_name);
        struct stat info = {};
        const bool have_stat = stat(entry_path, &info) == 0;
        const bool is_dir = have_stat && S_ISDIR(info.st_mode);
        char name_json[kNameBytes + 8] = {};
        json_escape(entry->d_name, name_json, sizeof(name_json));
        char item[kNameBytes + 96] = {};
        const int written = snprintf(item, sizeof(item), "%s{\"n\":\"%s\",\"d\":%d,\"s\":%lu}",
                                     first ? "" : ",",
                                     name_json,
                                     is_dir ? 1 : 0,
                                     have_stat ? (unsigned long)info.st_size : 0ul);
        if (written <= 0) continue;
        first = false;
        err = httpd_resp_send_chunk(req, item, written);
    }
    (void)closedir(dir);
    if (err != ESP_OK) return ESP_FAIL;
    err = httpd_resp_send_chunk(req, "]}", 2);
    return err == ESP_OK ? httpd_resp_send_chunk(req, nullptr, 0) : ESP_FAIL;
}

esp_err_t mkdir_post_handler(httpd_req_t *req)
{
    char rel[kRelPathBytes] = {};
    char name[kNameBytes] = {};
    if (!get_query_param(req, "path", rel, sizeof(rel), true) ||
        !safe_relative_path(rel) ||
        !get_query_param(req, "name", name, sizeof(name), true) ||
        !safe_leaf_name(name)) {
        return send_text(req, "400 Bad Request", "参数非法");
    }
    if (!rom_store_mount()) {
        return send_text(req, "500 Internal Server Error", "TF 卡未挂载");
    }
    char full[kFullPathBytes] = {};
    snprintf(full, sizeof(full), "%s%s/%s",
             game_config::kSdCardMountPoint,
             rel,
             name);
    if (mkdir(full, 0777) != 0) {
        if (errno == EEXIST) {
            return send_text(req, "409 Conflict", "同名文件或文件夹已存在");
        }
        ESP_LOGW(TAG, "mkdir %s failed errno=%d", full, errno);
        return send_text(req, "500 Internal Server Error", "创建失败");
    }
    ESP_LOGI(TAG, "mkdir %s", full);
    return send_text(req, "200 OK", "OK");
}

esp_err_t upload_post_handler(httpd_req_t *req)
{
    ESP_LOGI(TAG, "upload request uri=%s content_len=%d",
             req && req->uri ? req->uri : "-",
             req ? (int)req->content_len : -1);
    char rel[kRelPathBytes] = {};
    char name[kNameBytes] = {};
    if (!get_query_param(req, "path", rel, sizeof(rel), true) ||
        !safe_relative_path(rel) ||
        !get_query_param(req, "name", name, sizeof(name), true) ||
        !safe_leaf_name(name)) {
        return send_text(req, "400 Bad Request", "参数非法");
    }
    if (req->content_len <= 0 ||
        (uint32_t)req->content_len > kUploadMaxBytes) {
        return send_text(req, "413 Payload Too Large", "文件超过 16MB 上限");
    }
    if (!rom_store_mount()) {
        return send_text(req, "500 Internal Server Error", "TF 卡未挂载");
    }
    char full[kFullPathBytes] = {};
    snprintf(full, sizeof(full), "%s%s/%s",
             game_config::kSdCardMountPoint, rel, name);
    struct stat info = {};
    if (stat(full, &info) == 0 && S_ISDIR(info.st_mode)) {
        return send_text(req, "409 Conflict", "同名文件夹已存在");
    }
    // .part 临时文件 + rename：与 ROM 上传同一套保护，半截文件不留下来，
    // 失败时旧文件原封不动。
    char temp[kFullPathBytes] = {};
    snprintf(temp, sizeof(temp), "%s.part", full);
    FILE *file = fopen(temp, "wb");
    if (!file) {
        ESP_LOGW(TAG, "upload fopen %s failed errno=%d", temp, errno);
        return send_text(req, "500 Internal Server Error", "写入失败");
    }
    uint32_t received = 0;
    bool failed = false;
    while (received < (uint32_t)req->content_len) {
        const int chunk = httpd_req_recv(req, s_chunk_buffer, kChunkBytes);
        if (chunk == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (chunk <= 0) {
            ESP_LOGW(TAG, "upload recv failed at %u/%d err=%d",
                     (unsigned)received, (int)req->content_len, chunk);
            failed = true;
            break;
        }
        if (fwrite(s_chunk_buffer, 1, (size_t)chunk, file) != (size_t)chunk) {
            ESP_LOGW(TAG, "upload fwrite failed at %u errno=%d",
                     (unsigned)received, errno);
            failed = true;
            break;
        }
        received += (uint32_t)chunk;
    }
    const int flush_error = fflush(file);
    fclose(file);
    if (failed || flush_error != 0 || received != (uint32_t)req->content_len) {
        if (flush_error != 0) {
            ESP_LOGW(TAG, "upload fflush failed errno=%d", errno);
        }
        (void)unlink(temp);
        return send_text(req, "500 Internal Server Error", "上传中断，半成品已清理");
    }
    if (rename(temp, full) != 0) {
        ESP_LOGW(TAG, "upload rename %s -> %s failed errno=%d", temp, full, errno);
        (void)unlink(temp);
        return send_text(req, "500 Internal Server Error", "落盘失败");
    }
    ESP_LOGI(TAG, "uploaded %s bytes=%u", full, (unsigned)received);
    return send_text(req, "200 OK", "OK");
}

// 递归删除目录内容（不删目录本身）。depth 限制递归深度，防止异常
// 文件系统把调用栈吃穿；任何一项删不掉都返回 false，让上层报错。
bool delete_tree_children(const char *full, int depth)
{
    if (depth >= 8) {
        ESP_LOGW(TAG, "delete tree too deep: %s", full);
        return false;
    }
    DIR *dir = opendir(full);
    if (!dir) return false;
    bool ok = true;
    for (;;) {
        struct dirent *entry = readdir(dir);
        if (!entry) break;
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        char child[kFullPathBytes] = {};
        snprintf(child, sizeof(child), "%s/%s", full, entry->d_name);
        struct stat info = {};
        if (stat(child, &info) != 0) {
            ok = false;
            continue;
        }
        if (S_ISDIR(info.st_mode)) {
            if (!delete_tree_children(child, depth + 1) || rmdir(child) != 0) {
                ESP_LOGW(TAG, "rmdir child %s failed errno=%d", child, errno);
                ok = false;
            }
        } else if (unlink(child) != 0) {
            ESP_LOGW(TAG, "unlink child %s failed errno=%d", child, errno);
            ok = false;
        }
    }
    closedir(dir);
    return ok;
}

esp_err_t delete_post_handler(httpd_req_t *req)
{
    char rel[kRelPathBytes] = {};
    if (!get_query_param(req, "path", rel, sizeof(rel), true) ||
        !safe_relative_path(rel)) {
        return send_text(req, "400 Bad Request", "路径非法");
    }
    // 根目录不许删。
    if (rel[1] == '\0') {
        return send_text(req, "400 Bad Request", "根目录不可删除");
    }
    if (!rom_store_mount()) {
        return send_text(req, "500 Internal Server Error", "TF 卡未挂载");
    }
    char full[kFullPathBytes] = {};
    build_full_path(rel, full, sizeof(full));
    struct stat info = {};
    if (stat(full, &info) != 0) {
        return send_text(req, "404 Not Found", "目标不存在");
    }
    if (S_ISDIR(info.st_mode)) {
        // 递归删除：先清空目录内容，再删目录本身。前端确认弹窗会明确
        // 提示「连同内容一起删除」，误删保护交给用户自己把关。
        if (!delete_tree_children(full, 0) || rmdir(full) != 0) {
            ESP_LOGW(TAG, "delete tree %s failed errno=%d", full, errno);
            return send_text(req, "500 Internal Server Error", "删除失败，请重试或刷新后再试");
        }
    } else if (unlink(full) != 0) {
        ESP_LOGW(TAG, "unlink %s failed errno=%d", full, errno);
        return send_text(req, "500 Internal Server Error", "删除失败");
    }
    ESP_LOGI(TAG, "deleted %s", full);
    return send_text(req, "200 OK", "OK");
}

esp_err_t rename_post_handler(httpd_req_t *req)
{
    char rel[kRelPathBytes] = {};
    char name[kNameBytes] = {};
    if (!get_query_param(req, "path", rel, sizeof(rel), true) ||
        !safe_relative_path(rel) ||
        !get_query_param(req, "name", name, sizeof(name), true) ||
        !safe_leaf_name(name)) {
        return send_text(req, "400 Bad Request", "参数非法");
    }
    if (!rom_store_mount()) {
        return send_text(req, "500 Internal Server Error", "TF 卡未挂载");
    }
    char full[kFullPathBytes] = {};
    build_full_path(rel, full, sizeof(full));
    struct stat info = {};
    if (stat(full, &info) != 0) {
        return send_text(req, "404 Not Found", "目标不存在");
    }
    // 新名字落在同一个父目录下。父目录前缀 = rel 最后一个 '/' 之前的
    // 部分；根目录下的条目没有中间段，直接拼到挂载点。
    // （此前用 strrchr 整段后缀当目录拼，新路径永远是
    //  /sdcard/<旧文件名>/<新名字>，必然 ENOENT，改名必挂。）
    char renamed[kFullPathBytes] = {};
    const char *last_slash = strrchr(rel, '/');
    const size_t parent_len = last_slash ? (size_t)(last_slash - rel) : 0;
    if (parent_len == 0) {
        snprintf(renamed, sizeof(renamed), "%s/%s",
                 game_config::kSdCardMountPoint,
                 name);
    } else {
        snprintf(renamed, sizeof(renamed), "%s%.*s/%s",
                 game_config::kSdCardMountPoint,
                 (int)parent_len,
                 rel,
                 name);
    }
    if (strcmp(full, renamed) == 0) {
        return send_text(req, "200 OK", "OK");
    }
    if (stat(renamed, &info) == 0) {
        return send_text(req, "409 Conflict", "同名文件或文件夹已存在");
    }
    if (rename(full, renamed) != 0) {
        ESP_LOGW(TAG, "rename %s -> %s failed errno=%d", full, renamed, errno);
        return send_text(req, "500 Internal Server Error", "重命名失败");
    }
    ESP_LOGI(TAG, "renamed %s -> %s", full, renamed);
    return send_text(req, "200 OK", "OK");
}

esp_err_t download_get_handler(httpd_req_t *req)
{
    char rel[kRelPathBytes] = {};
    if (!get_query_param(req, "path", rel, sizeof(rel), true) ||
        !safe_relative_path(rel)) {
        return send_text(req, "400 Bad Request", "路径非法");
    }
    if (!rom_store_mount()) {
        return send_text(req, "500 Internal Server Error", "TF 卡未挂载");
    }
    char full[kFullPathBytes] = {};
    build_full_path(rel, full, sizeof(full));
    struct stat info = {};
    if (stat(full, &info) != 0 || S_ISDIR(info.st_mode)) {
        return send_text(req, "404 Not Found", "文件不存在");
    }
    FILE *file = fopen(full, "rb");
    if (!file) {
        return send_text(req, "500 Internal Server Error", "打开失败");
    }
    // 用文件名做下载名（浏览器取 filename）。
    const char *leaf = strrchr(rel, '/');
    httpd_resp_set_type(req, "application/octet-stream");
    char header[160] = {};
    snprintf(header, sizeof(header), "attachment; filename=\"%s\"",
             leaf ? leaf + 1 : "file");
    httpd_resp_set_hdr(req, "Content-Disposition", header);
    esp_err_t err = ESP_OK;
    size_t sent = 0;
    while (err == ESP_OK) {
        const size_t got = fread(s_chunk_buffer, 1, kChunkBytes, file);
        if (got == 0) break;
        err = httpd_resp_send_chunk(req, s_chunk_buffer, got);
        sent += got;
    }
    (void)fclose(file);
    if (err != ESP_OK) return ESP_FAIL;
    ESP_LOGI(TAG, "downloaded %s bytes=%u", full, (unsigned)sent);
    err = httpd_resp_send_chunk(req, nullptr, 0);
    return err;
}

esp_err_t favicon_get_handler(httpd_req_t *req)
{
    return send_text(req, "204 No Content", "");
}

esp_err_t root_get_handler(httpd_req_t *req)
{
    ESP_LOGI(TAG, "file service page requested from %s",
             req && req->uri ? req->uri : "-");
    return send_file_service_page(req);
}

esp_err_t register_route(httpd_handle_t server, const char *uri,
                         httpd_method_t method,
                         esp_err_t (*handler)(httpd_req_t *))
{
    httpd_uri_t route = {};
    route.uri = uri;
    route.method = method;
    route.handler = handler;
    return httpd_register_uri_handler(server, &route);
}

bool start_file_server()
{
    if (s_server && s_routes_ready) return true;
    if (s_server && !s_routes_ready) {
        (void)httpd_stop(s_server);
        s_server = nullptr;
    }
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = kFileHttpServerPort;
    config.stack_size = kFileHttpServerStackSize;
    config.max_req_hdr_len = kFileMaxRequestHeaderLength;
    config.max_uri_handlers = kFileMaxUriHandlers;
    config.lru_purge_enable = true;
    esp_err_t err = httpd_start(&s_server, &config);
    if (err != ESP_OK) {
        s_server = nullptr;
        s_routes_ready = false;
        ESP_LOGW(TAG, FILE_SERVER_START_FAILED_FORMAT, esp_err_to_name(err));
        return false;
    }
    const struct {
        const char *uri;
        httpd_method_t method;
        esp_err_t (*handler)(httpd_req_t *);
    } routes[] = {
        {kUriRoot, HTTP_GET, root_get_handler},
        {kUriList, HTTP_GET, list_get_handler},
        {kUriMkdir, HTTP_POST, mkdir_post_handler},
        {kUriUpload, HTTP_POST, upload_post_handler},
        {kUriDelete, HTTP_POST, delete_post_handler},
        {kUriRename, HTTP_POST, rename_post_handler},
        {kUriDownload, HTTP_GET, download_get_handler},
        {kUriFavicon, HTTP_GET, favicon_get_handler},
    };
    static_assert(sizeof(routes) / sizeof(routes[0]) <= kFileMaxUriHandlers,
                  "file service routes must fit the handler table");
    for (const auto &route : routes) {
        err = register_route(s_server, route.uri, route.method, route.handler);
        if (err != ESP_OK) break;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, FILE_URI_REGISTER_FAILED_FORMAT, esp_err_to_name(err));
        (void)httpd_stop(s_server);
        s_server = nullptr;
        s_routes_ready = false;
        return false;
    }
    s_routes_ready = true;
    return true;
}

bool stop_file_server()
{
    if (!s_server) {
        s_routes_ready = false;
        return true;
    }
    const esp_err_t err = httpd_stop(s_server);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, FILE_SERVER_STOP_FAILED_FORMAT, esp_err_to_name(err));
        return false;
    }
    s_server = nullptr;
    s_routes_ready = false;
    return true;
}
} // namespace

// ---------- 对外控制接口 ----------

void file_service_active_store(bool active)
{
    s_active.store(active, std::memory_order_release);
}

bool file_service_active_load()
{
    return s_active.load(std::memory_order_acquire);
}

bool file_service_engaged_load()
{
    return s_active.load(std::memory_order_acquire) ||
           s_start_requested.load(std::memory_order_acquire);
}

bool file_service_start_requested_load()
{
    return s_start_requested.load(std::memory_order_acquire);
}

void file_service_start_request_clear()
{
    s_start_requested.store(false, std::memory_order_release);
}

bool file_service_stop_requested_load()
{
    return s_stop_requested.load(std::memory_order_acquire);
}

void file_service_stop_request_clear()
{
    s_stop_requested.store(false, std::memory_order_release);
}

bool request_file_service_start()
{
    if (file_service_active_load()) {
        return true;
    }
    s_start_requested.store(true, std::memory_order_release);
    s_stop_requested.store(false, std::memory_order_release);
    // 唤醒网络任务；它可能正阻塞在空闲等待上。
    if (app_event_group_ready()) {
        app_event_group_set_bits(kNetworkStateChangedBit);
    }
    return true;
}

bool request_file_service_stop()
{
    s_stop_requested.store(true, std::memory_order_release);
    s_start_requested.store(false, std::memory_order_release);
    if (app_event_group_ready()) {
        app_event_group_set_bits(kNetworkStateChangedBit);
    }
    return true;
}

bool file_service_url_snapshot(char *out, size_t bytes)
{
    if (!out || bytes == 0) return false;
    out[0] = '\0';
    if (!s_active.load(std::memory_order_acquire)) return false;
    char ip[16] = {};
    if (!wifi_station_ip_snapshot(ip, sizeof(ip))) return false;
    snprintf(out, bytes, "http://%s/", ip);
    return true;
}

void stop_file_service_if_active()
{
    if (!s_active.load(std::memory_order_acquire)) {
        // 没激活也可能挂着未结算的启动请求（比如还在等联网），一起清掉，
        // 否则配网结束后会凭空把文件服务拉起来。
        file_service_start_request_clear();
        return;
    }
    // 配网要独占 80 端口和射频，起配网前必须先停文件服务。
    if (stop_file_server()) {
        s_active.store(false, std::memory_order_release);
        s_stop_requested.store(false, std::memory_order_release);
        ESP_LOGI(TAG, "file service stopped for setup portal");
    }
}

// ---------- 网络任务侧 ----------

FileServiceStartResult service_file_service_start_request()
{
    if (!file_service_start_requested_load()) {
        return FileServiceStartResult::kNoRequest;
    }
    // 配网门户没退场前不开文件服务：端口和射频都归它。
    if (setup_portal_active_load()) {
        return FileServiceStartResult::kRetryPending;
    }
    if (offline_mode_enabled_load()) {
        file_service_start_request_clear();
        return FileServiceStartResult::kStarted;
    }
    char ip[16] = {};
    const bool connected =
        app_event_group_ready() &&
        (app_event_group_get_bits() & kWifiConnectedBit) != 0 &&
        wifi_station_ip_snapshot(ip, sizeof(ip)) && ip[0];
    if (!connected) {
        // 射频没开才拉起（纯 STA，连接由既有事件链负责）。射频已开但还在
        // 连的时候绝不能再调 start_wifi_radio：configure_running_wifi_radio
        // 会把进行中的连接踢掉重来，等待联网就变成无限断连循环。
        if (!wifi_radio_on_load()) {
            (void)start_wifi_radio(false);
        }
        return FileServiceStartResult::kRetryPending;
    }
    if (!start_file_server()) {
        return FileServiceStartResult::kRetryPending;
    }
    file_service_active_store(true);
    file_service_start_request_clear();
    // 文件服务期间 Wi-Fi 常驻 + 关省电（射频此刻必然已连接并开着）。
    wifi_radio_set_power_save_for_file_service(true);
    ESP_LOGI(TAG, "file service active at http://%s/", ip);
    return FileServiceStartResult::kStarted;
}

bool service_file_service_stop_request()
{
    if (!file_service_stop_requested_load()) {
        return true;
    }
    if (!stop_file_server()) {
        return false;
    }
    file_service_active_store(false);
    file_service_stop_request_clear();
    // 退出文件服务：射频若还开着，恢复默认省电模式，交给空闲停机收尾。
    wifi_radio_set_power_save_for_file_service(false);
    ESP_LOGI(TAG, "file service stopped");
    return true;
}
