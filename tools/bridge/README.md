# Agent 状态桥（PC 侧）

这组脚本跑在 PC 上，配合固件的 AI 助手页工作。它们只做三件事，不依赖本地大模型：

1. 在本机提供 Agent 状态服务 `GET /status`，供设备的 AI 状态视图读取上下文占比、会话标题和同步耗时；
2. 用 mode 31 把本机当前 IP 写进设备 NVS，DHCP 变化后不必重烧固件；
3. 在 Agent 回答结束时，按标签触发设备播放 TF 卡上预生成的语音片段。

对话本身仍然发生在 ChatGPT、Claude 等 Agent 里，这里只负责把状态和语音送到板子上。会话气泡由 HachimoDock 客户端通过 mode 2 推，桥服务不推快照，否则会和客户端打架、覆盖真实会话内容。

## 文件

| 脚本 | 作用 |
|---|---|
| `bridge_service.py` | 常驻桥服务。拉起 `/status` 服务、写入设备 PC 地址、检测会话结束时触发 mode 30 语音。不推 mode 2 快照 |
| `lan_bridge.py` | HachimoDock 兼容 LAN 协议客户端，其他脚本都基于它。也可单独跑 `--status` / `--probe` / `--tone` / `--text` |
| `agent-status-server`（在 `RLCD_CLOCK/tools/` 下） | 只读 `~/.workbuddy/workbuddy.db` 的状态服务，桥服务直接加载它，不复制一份逻辑 |
| `set_pc.py` | 单独用 mode 31 把本机 `http://<IP>:8791/status` 写进设备 NVS |
| `say.py` | 单独用 mode 30 触发一条语音，例如 `python3 say.py done` |
| `tts.py` | 火山 / 豆包 TTS v3 双向流客户端，输出 16 kHz 单声道 S16LE PCM |
| `voice_pack.py` | 批量生成语音片段到 `tools/voice_pack/<标签>/NN.pcm` 并写 `manifest.json` |
| `voice_push.py` | 通过设备文件服务把 `tools/voice_pack/` 上传到 TF 卡 `/sdcard/voice/` |

## 环境

- macOS，Python 3（脚本用了 `X | Y` 类型标注，需要 3.10+）
- 第三方依赖只有 `cryptography`（LAN 帧和客户端 TTS 配置都用 AES-GCM）：

  ```bash
  python3 -m pip install cryptography
  ```

- 生成语音片段需要客户端「API 配置」里保存过语音合成 Key。脚本从 `~/Library/Application Support/com.petmanager.desktop/` 读取加密配置，没有 Key 会直接报错，不会联网乱试。
- 写设备地址和触发语音前，设备要停留在 AI 助手页，LAN 服务只在进入该页期间开启。
- 配对密钥保存在 `~/.claw-pet/lan-agent/`。第一次先在 AI 助手页用客户端完成配对，或按 BOOT 双击清除旧密钥后重配。

## 常用命令

```bash
cd tools/bridge

# 先确认能连上板子、能读到状态
python3 lan_bridge.py --status
python3 lan_bridge.py --probe

# 只读一轮状态，验证链路
python3 bridge_service.py --once

# 常驻运行（间隔 3 秒轮询一次状态）
python3 bridge_service.py --interval 3

# 只推状态，不自动播语音
python3 bridge_service.py --no-voice

# 手动触发一条语音
python3 say.py done

# 只把本机地址写进设备，不改其他东西
python3 set_pc.py
```

`bridge_service.py` 的行为：

- 本机 8791 已被占用时复用现有服务，不抢端口、不打断已有进程；
- 启动时用 mode 31 把当前局域网 IP 写进设备 NVS，DHCP 变化后不必重烧固件；
- 每轮只读一次状态，用于语音状态机判定，不向设备推任何显示内容；
- 会话气泡由 HachimoDock 客户端推 mode 2，桥服务不推，避免覆盖客户端内容；
- 发现状态从 `working` 变成 `completed` 或 `active`，就发 mode 30 触发语音，默认标签 `done`，可用 `--voice-tag` 改；
- 设备不在 AI 页时，写入和语音触发会打印错误但不会退出，等页面打开后下一轮自动恢复。

## 生成并上传语音片段

```bash
cd tools/bridge

# 生成到 tools/voice_pack/
python3 voice_pack.py

# 设备进入文件服务后，上传到 /sdcard/voice/
python3 voice_push.py <设备IP>
```

片段格式是 16 kHz 单声道 S16LE 裸流，火山 TTS 默认输出就是这个格式，固件不做重采样。内置九个标签，`greet`、`ack`、`wait`、`done`、`fail`、`ask`、`note`、`bye`、`default`。同标签内随机挑选，避免同一句话每次都是同一段录音。`tools/voice_pack/` 是生成产物，已在 `.gitignore` 里排除，不会进仓库。

## 开机自启（launchd）

仓库里附了 `com.workbuddy.agent-status-bridge.plist` 模板，要替换四个占位符：

| 占位符 | 填什么 |
|---|---|
| `__REPO_ROOT__` | 仓库绝对路径，例如 `/Users/you/ESP32-S3-RLCD-4.2-ReflectDesk` |
| `__HOME__` | `echo $HOME` 的结果 |
| `__PYTHON__` | 已安装 `cryptography` 的 Python 绝对路径 |
| `__PYTHON_BIN__` | 上面那个 Python 所在的目录 |

模板用 `env -i` 清掉代理变量，避免本机代理干扰局域网连接。改好后：

```bash
cp com.workbuddy.agent-status-bridge.plist ~/Library/LaunchAgents/
launchctl bootstrap gui/$(id -u) ~/Library/LaunchAgents/com.workbuddy.agent-status-bridge.plist
launchctl kickstart -k gui/$(id -u)/com.workbuddy.agent-status-bridge
```

`KeepAlive` 打开后进程退出会被自动拉起。日志默认写到仓库根下的 `bridge_service.out.log` 和 `bridge_service.err.log`。

## LAN 协议速查

帧头是 `[mode u8][len u16 BE]`。请求用 AES-GCM nonce 首字节 `0x00`，回执用 `0x01`。mode 0 / 2 的回执只有 16 字节 tag，没有两字节长度前缀，其余 mode 是 `[len u16][密文][tag]`。

| mode | 含义 | body | 回执 |
|---|---|---|---|
| 0 | PROBE | 空 | 仅认证 tag |
| 2 | SNAPSHOT | JSON，顶层只允许 `source` / `status` / `sessions` / `speech` | 仅认证 tag。由客户端推，桥服务不用 |
| 5 | SRP-6a 配对 | 配对数据 | 配对结果 |
| 6 | DEVICE_STATUS | 空 | 带 `rtcErr` / `vclErr` / `vclBusy` / `statusUrl` |
| 13 | RTC 握手 | 握手数据 | RTC 通道 |
| 30 | VOICE | 标签串，如 `done` | `{"ok":1,"err":"","clips":3}` |
| 31 | SET_STATUS_URL | URL 字符串 | `{"ok":1,"url":"..."}` |

`ok:1` 只表示播放任务已经起来，真正的播放在异步任务里。要确认有没有播成功，等一两秒后用 mode 6 读 `vclErr`。

## 已知限制

- LAN 服务只在 AI 助手页停留期间开启，离开页面后客户端快照推送和桥的语音触发都会断开；
- `tts.py` 读取的是客户端加密配置，客户端改了配置存储位置就要同步改 `SETTINGS_DIR`；
- 语音片段要先上传进 TF 卡，桥服务本身不合成、不传音频数据，只发一个标签。
