# Agent Status Server

PC 端 Agent 状态服务，供 ESP32-S3 反射屏设备（ReflectDesk）通过局域网 HTTP 拉取 WorkBuddy 的实时工作状态。

- 仅使用 Python 3 标准库，无第三方依赖。
- 只读打开 `~/.workbuddy/workbuddy.db`，不缓存，每次请求重新读库。
- 默认监听 `0.0.0.0:8791`，设备可跨机访问。

## 启动

```bash
cd /Users/songwuyuan/WorkBuddy/2026-10-21-17-56-52/esp32-gameboy/RLCD_CLOCK/tools/agent-status-server
python3 server.py
```

如需后台运行（不要用 `nohup` / `setsid` / `disown`）：

```bash
python3 server.py > /tmp/agent-status-server.log 2>&1 &
```

终端会打印监听地址和每次 `/status` 请求日志。停止服务用 `Ctrl+C`；后台进程可用 `lsof` 找到 PID 后 `kill`。

## 局域网访问

本机自检：

```bash
curl -s http://127.0.0.1:8791/status
curl -s http://127.0.0.1:8791/health
```

设备端访问（本机局域网 IP 为 `192.168.31.91`）：

```text
http://192.168.31.91:8791/status
```

如果 IP 变化，用 `ipconfig getifaddr en0` 重新确认。

## HTTP 接口

| 方法 | 路径 | 返回 | 说明 |
| --- | --- | --- | --- |
| GET | `/status` | `200` + `application/json; charset=utf-8` | 实时状态 JSON，字段见下表 |
| GET | `/health` | `200` + `text/plain; charset=utf-8` | 纯文本 `ok` |
| OPTIONS | 任意 | `204` | CORS 预检，带 `Access-Control-Allow-*` |
| 其它 | 任意 | `404` | 纯文本 `not found` |

`/status` 正常返回示例：

```json
{
  "source": "WorkBuddy",
  "state": "working",
  "state_text": "执行中",
  "session_title": "反射屏游戏机",
  "detail": "请求已收到 · 正在处理会话",
  "used": 118934,
  "size": 300000,
  "pct": 40,
  "updated_at": "20:11",
  "ts_ms": 1796560264818
}
```

异常时返回同样 9 个字段的降级 JSON：`state=offline`、`state_text=未连接`、`session_title=状态读取失败`、`detail=PC 状态服务异常`，数值均为 `0`，`updated_at=--`，`ts_ms=0`，并在 stderr 打印错误堆栈。

### 字段含义

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `source` | string | 固定 `WorkBuddy` |
| `state` | string | 会话 `status` 原值，如 `working` / `active` / `completed` / `offline` |
| `state_text` | string | `state` 的中文映射，如 `执行中` / `活动中` / `已完成` / `未连接` |
| `session_title` | string | 优先 `custom_title`，否则 `title`，最多 40 个字符，空则 `无会话` |
| `detail` | string | 过渡态文案，最多 30 个字符 |
| `used` | int | 上下文窗口已用 token；无记录为 `0` |
| `size` | int | 上下文窗口总 token；无记录为 `0` |
| `pct` | int | `size > 0` 时为 `round(used * 100 / size)`，否则 `0` |
| `updated_at` | string | 会话 `updated_at` 毫秒时间戳转本机本地时间的 `HH:MM` |
| `ts_ms` | int | 会话 `updated_at` 原始毫秒时间戳 |

会话选择规则：优先取 `deleted_at IS NULL` 且 `status IN ('working','active')` 的 `updated_at DESC` 第一行；没有则退回 `deleted_at IS NULL` 的 `updated_at DESC` 第一行。

## 修改端口

```bash
python3 server.py --port 8792
# 或
python3 server.py -p 8792
```

然后设备端改访问 `http://192.168.31.91:8792/status`。端口范围 1–65535。

## 排查

- **数据库被锁 / 状态一直 offline**：服务使用 `mode=ro` 只读 URI、`timeout=5.0` 和 `PRAGMA busy_timeout=5000`，不会锁住 WorkBuddy 主进程。若仍失败，查看 `/tmp/agent-status-server.log` 中的 stderr 堆栈；确认 `~/.workbuddy/workbuddy.db` 存在且当前用户可读；稍后重试。
- **端口占用**：`lsof -nP -iTCP:8791 -sTCP:LISTEN` 查看占用进程；结束它或改用 `--port`。
- **设备连不上**：确认设备与 PC 在同一局域网，PC 防火墙允许 8791；重新用 `ipconfig getifaddr en0` 获取 IP。不要用 `127.0.0.1` 作为设备访问地址。
- **中文乱码**：设备端按 UTF-8 解码响应体；服务端已使用 `ensure_ascii=False` 和 `charset=utf-8`。
- **字段不符合契约**：检查是否误连到了旧端口或其它服务；`/status` 固定返回 9 个字段。
