// 文件服务模块内部状态存取，仅 file_service.cpp 与网络任务编排层使用。
#pragma once

void file_service_active_store(bool active);
bool file_service_start_requested_load();
void file_service_start_request_clear();
bool file_service_stop_requested_load();
void file_service_stop_request_clear();
