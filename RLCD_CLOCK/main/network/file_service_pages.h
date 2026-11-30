// 组装文件服务管理页 HTML 并发送。
#pragma once

#include <esp_http_server.h>

esp_err_t send_file_service_page(httpd_req_t *req);
