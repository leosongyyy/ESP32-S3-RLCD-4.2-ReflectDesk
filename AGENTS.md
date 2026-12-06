# AGENTS.md —— 给 AI Agent 的二次开发说明书

> 这份文件面向在本仓库做二次开发的 AI agent 与开发者，记录项目事实、构建流程、
> 架构约定，以及一路踩过的坑。读 `README.md` 了解「项目是什么」，读这份了解
> 「怎么安全地改它」。动手前先通读，尤其是「避坑清单」一节。

---

## 1. 项目定位（先建立正确心智模型）

- 项目名 **常亮桌面台 · ReflectDesk**，当前版本 **v1.9**。
- 硬件：ESP32-S3-WROOM-1-N16R8 + **4.2 英寸 400×300 反射式液晶屏（RLCD）**，驱动 IC **ST7305**，单色 1bpp。
- 屏幕**靠环境光显像、无需背光**，靠持续的低功耗刷新维持画面。
- ⚠️ **这不是电子纸 / 墨水屏**。RLCD **断电即消失，没有双稳态保像**。
  「断电保像 / 双稳态」是电子纸（E-Paper 微胶囊电泳）的专属特性。微雪产品页写的
  "e-paper-like" 只说观感，"断电不丢时间" 指板载独立 RTC 电池，都与屏幕保像无关。
  文档里禁止写「断电保像 / 断电保持画面」，正确表述见 `README.md` 与 `README_EN.md`。
- 功能：天气时钟、番茄钟、Game Boy 模拟器、TXT/EPUB 阅读、音乐播放（LRC 歌词）、
  新闻看板、AI 助手、浏览器文件服务、设置。AI 助手页读取 PC Agent 状态并通过局域网接收会话快照与语音触发。
- 本分支**不含 OTA 在线升级**（源码里仍保留 `main/ota/` 目录与分区名 `ota_0`，
  但对外不提供 OTA，升级走 GitHub Release 烧录）。详见 `README.md`「构建与烧录」。

### 目录与关键路径

工作区根：`/Users/songwuyuan/WorkBuddy/2026-10-21-17-56-52`（下面记为 `<WS>`）
git 仓库根：`<WS>/esp32-gameboy`（`RLCD_CLOCK/` 只是子目录，**没有独立 `.git`**）

| 路径 | 作用 |
|---|---|
| `RLCD_CLOCK/main/` | 固件业务模块（ui / news / game / book / music / network / audio / input / core / pomodoro / alarm / sensors / storage / assets） |
| `RLCD_CLOCK/components/` | 板级支持 `app_bsp` / `port_bsp`、`minigb_apu`、`ExternLib` |
| `RLCD_CLOCK/tools/check_deps.py` | 构建期依赖方向守卫（见 §5） |
| `RLCD_CLOCK/tests/` | 主机端单测 + 离线界面预览脚本（生成本项目所有配图） |
| `RLCD_CLOCK/partitions.csv` | 分区表（app 12MB / assets 2MB / roms 1.875MB） |
| `main/core/app_metadata.cpp` | **版本号 `APP_VERSION` 定义处**，发版必改 |
| `docs/User_zh.md` / `docs/User.md` | 用户手册（简中 / 英文） |
| `docs/User_Detailed_zh.md` / `docs/User_Detailed.md` | 用户详细说明 |
| `README.md` / `README_EN.md` | 项目门面文档，**必须成对同步** |
| `<WS>/build-game` | **唯一有效构建目录**（不是 `RLCD_CLOCK/build`） |
| `<WS>/idfenv.sh` / `<WS>/flash.sh` | 编译 / 烧录封装脚本（在仓库外，见 §2） |

---

## 2. 环境与构建（最高优先级，唯一正确方式）

本机有一套已经配好的封装脚本，**所有编译 / 烧录必须走它**。不要手动 source、
不要手动拼 PATH、不要碰工具链子模块。

### 标准编译命令（复制即用）

```bash
cd /Users/songwuyuan/WorkBuddy/2026-10-21-17-56-52 && \
./idfenv.sh bash -c 'cd esp32-gameboy/RLCD_CLOCK && \
  idf.py -B /Users/songwuyuan/WorkBuddy/2026-10-21-17-56-52/build-game build' 2>&1 | tail -50
```

`idfenv.sh` 用 `env -i` 隔离宿主环境，固定 Python 3.13 + IDF **v5.5.3**
（`/Volumes/mac_mini/esp/esp-idf-v5.5.3`，子模块完整）。

### 标准烧录命令

```bash
cd /Users/songwuyuan/WorkBuddy/2026-10-21-17-56-52 && \
./flash.sh flash --port /dev/cu.usbmodem21101
```

`flash.sh` 自动探测串口并显式 `-C` 指定工程目录（少了 `-C`，`idf.py` 会把工作区根
当工程、报 `CMakeLists.txt not found`）。参数：`flash` 只烧录，`monitor` 只监视，
不带参数则烧录+监视。

### 环境铁律

- ❌ **不要** `source ~/esp/esp-idf/export.sh`。本机 `~/esp/esp-idf` 是 **5.5.6** 且
  `components/esp_wifi/lib` 子模块为空，链接时报缺 `libcore.a`；曾为此去动子模块，
  污染了 `sdkconfig` 和 `dependencies.lock`（版本号被改成 5.5.6），最后全部回滚。
- 若编译报环境错，先检查是不是绕过了 `idfenv.sh`，而不是重新整理环境。
- 若 `git status` 出现 `sdkconfig` / `dependencies.lock` 被改，恢复：
  ```bash
  cd esp32-gameboy && git checkout -- RLCD_CLOCK/sdkconfig RLCD_CLOCK/dependencies.lock
  ```
- 首次构建由 ESP-IDF 组件管理器按 `dependencies.lock` 拉取依赖到
  `RLCD_CLOCK/managed_components/`，该目录不入库、需联网。

---

## 3. Git / GitHub 操作约定

- 本机 `~/.gitconfig` **没有** user.name / user.email。repo-local 已配
  `leosongyyy <leosongyyy@users.noreply.github.com>`；新克隆若缺失，按此写入 repo-local，**不要动全局**。
- `git push` / 任何访问 github.com 的操作**必须绕开本机代理**，否则 `CONNECT tunnel failed 502`
  或 `Empty reply`。统一前缀：
  ```bash
  env -u HTTPS_PROXY -u HTTP_PROXY -u ALL_PROXY -u https_proxy -u http_proxy -u all_proxy <命令>
  ```
- 本机**没装 `gh`，也没装 `brew`**。GitHub Release / tag 等走 REST API：
  - PAT 从 macOS 钥匙串取，不打印：
    ```bash
    printf "protocol=https\nhost=github.com\n" | git credential-osxkeychain get
    ```
  - Python `subprocess` 里 credential helper 可能返回空（沙箱），改用 shell 管道取 TOKEN 再 export 给脚本。
  - 资产上传走 `https://uploads.github.com/repos/<owner>/<repo>/releases/<id>/assets?name=<文件名>`。
  - 脚本里**永远不要打印 token**。
- push 偶发 `Empty reply from server` 是网络抖动，**原样重试即可**，不要改命令。

### 发版流程（以 v1.9 为模板）

1. 改 `main/core/app_metadata.cpp` 的 `APP_VERSION`，同步 README 里的版本号。
2. 用 §2 命令重新编译（版本号进 bin，`strings weather_clock.bin` 可见）。
3. commit → tag → 绕代理 push main + tag。
4. 创建 Release，上传四个资产，按各自偏移烧录：

| 资产 | 偏移 | 说明 |
|---|---|---|
| `bootloader_vX.Y.bin` | `0x0` | |
| `partition-table_vX.Y.bin` | `0x8000` | |
| `ota_data_initial_vX.Y.bin` | `0xf000` | |
| `weather_clock_vX.Y.bin` | `0x20000` | app，已有设备升级只烧这个 |

- ⚠️ **资产文件名不要改**（改名会让已发布下载链接失效）；正文里说明
  `weather_clock_vX.Y.bin` 就是 app 固件即可。
- ⚠️ **app bin 不能刷到 `0x0`**。
- Release name 格式「vX.Y · 简述」，body 含变更清单 + 4 资产表（偏移/大小/SHA256）+ 烧录提示。
- 仓库已改名 `ESP32-S3-RLCD-4.2-ReflectDesk`（旧名 WeatherClock-Studio 由 GitHub 301 重定向）。

---

## 4. 输入语义（改按键前必读）

两个实体键靠时长区分单击 / 双击 / 长按。

| 场景 | 操作 | 效果 |
|---|---|---|
| 主菜单 | BOOT 单击 / 双击 | 右移一格 / 进手柄绑定页 |
| 主菜单 | KEY 单击 / 长按 | 左移一格 / **长按进入模块** |
| 任意页 | BOOT + KEY 同按 | 回主菜单 |
| 天气钟 | BOOT 短按 / KEY 短按 | 切子页 / 回主菜单 |
| 番茄钟 | BOOT 单击 / 双击；KEY 单击 / 双击 | 开始暂停 / 切 MODE；回主页 / 重置 |
| 音乐 | BOOT 单击 / 双击；KEY 单击 | 播放暂停 / 下一曲；回主页（不停播） |
| 新闻 | KEY 单击 / 双击 / 长按；BOOT 单击 / 双击；START | 下一条 / 下一分类 / 回主页；弹窗 / 刷新 / 刷新 |
| 游戏 ROM 列表 | BOOT 短按；KEY 短按 | 移动焦点；开始游戏 / 调音量 |
| 游戏中 | BOOT+KEY 同按 600ms / 1.5s；LB+RB | 暂停 / 退出；回主页 |

- 蓝牙手柄全局通用（游戏运行页除外）：LB+RB 回主页（最高优先级）、方向键移动、
  左右长按切页、A 确认、B 返回。离线 5 分钟自动关闭。
- ⚠️ 主菜单**曾用 KEY 双击进模块，与「KEY 单击左移」冲突**（快速连按经过 GAMES 卡会误判双击、
  跳进 ROM 列表）。已改为 KEY 长按进模块；**不要再改回双击语义**。
- ⚠️ 长按进模块后，同一次 KEY 松手会被新页面当成单击，曾导致「进模块马上弹回主页」。
  用 `s_swallow_key_release_after_activate` 吞掉跨页释放，改导航时别破坏它。
- 双击窗口 BOOT/KEY 多为 300ms；BOOT 双击历史上因窗口太短用户按太慢被判成单击（遗留观察项）。
- 常量：`kGamepadExitHoldMs = 1500`、`kGamepadPauseHoldMs = 600`。

---

## 5. 架构约定与硬约束

### 显示 / DMA（踩过大坑，改动前必读）

- 面板打包布局：1bpp，`index = byte_x * 75 + block_y`；一帧 15000 字节。
- `components/port_bsp/display_bsp.cpp` 的 `RLCD_Sendbuffera()`：
  - 每块传输**前**用 `heap_caps_get_largest_free_block(MALLOC_CAP_DMA)` 实时判断。
  - DMA 紧张（`< kRlcdTxDmaHeadroomBytes = kRlcdTxChunkBytes*2`）或 quiet 模式时，
    降级到 **512B 小块**（`kRlcdOtaTxChunkBytes`），且**每块后加 `RLCD_WaitForPendingColorTransfers()` barrier 同步排空**。
  - DMA 充足时走 2048B 块（`kRlcdTxChunkBytes`）+ 末尾统一 barrier 的快速路径。
- ⚠️ **只在函数入口判断一次 DMA 是无效的**：esp_lcd `tx_color` 是异步 queue，
  每块占一块内部 priv TX buffer，等队列排空才释放；一次性排 8 块，中途 DMA 被 BLE/WiFi/音频
  挤到 largest≈1600B 就在 offset=4096 连续失败，表现为**子页面只刷左半边、右边残留上级菜单**。
  必须在逐块循环里动态降级 + 同步释放。改显示代码务必保留这个结构。

### 灰度 / 抖动

- 4 级灰度靠**空间抖动**（面积换灰度）。⚠️ **绝不能用时间抖动**（逐帧交替图案），
  反射屏刷新慢，会变成缓慢刺眼的闪烁并放大残影。图案每帧固定。
- 默认 `kDitherMode = kDitherSpatialBayer4x4`（4×4 Bayer 有序抖动，在 160×144 原生分辨率
  上按 4×4 阈值矩阵决定黑白，再 2× 最近邻放大）。旧默认 2×2 空间 PWM 保留作回退。
- 灰度密度 `{16,12,4,0}`（`kShadeLevel`）来自 DMG 真实调色板相对亮度，**不是均分**；
  改成均分会失去亮部层次。定义与一堆 `static_assert` 都在 `main/game/game_config.h`。

### 任务与内存（先开音乐再进游戏的坑）

- 常驻任务优先级刻度：`network=4 / ui=3 / button=2`；`news_sync=3`。
- 游戏任务 `kTaskPriority = 5`（常驻最高），栈 **16384 字节**；音频任务 prio=8、栈 6144。
- ⚠️ **先开音乐再进游戏曾卡在「只有两侧 UI、ROM 起不来」**。真正根因不是优先级，
  是**内部 RAM 碎片**导致 `xTaskCreatePinnedToCore(gameboy_task_entry, 16384)` 失败：
  原顺序先启音频（6KB 栈+codec+I2S DMA），音乐常驻 12KB 栈 + 未释放的 codec/I2S 缓冲把堆切碎，
  16KB 连续块分不出。两侧 UI 是更早的整屏 `game_fb_prepare_surface()` 推的，故停在那。
- 修法（`gameboy_runtime.cpp` + `ui_game.cpp`），改动时不要破坏：
  1. **大块优先**：先建 16KB 游戏任务，再 `game_audio_start()`（6KB），失败可静音。
  2. `s_audio_ready` 原子门闸：游戏任务首帧等音频 init 完再跑，避免 APU 寄存器竞争。
  3. 进游戏前 `music_player_yield_audio(kGameEntryAudioYieldMs)`**同步**等待播放门归还
     codec / 电源锁 / I2S DMA（不要预发 `MUSIC_CMD_STOP`，会把状态置 STOPPED 令 yield 提前返回）。
  4. 失败分支打印 internal_free/largest/dma_largest/psram_free 诊断。
- 进游戏还会 `news_request_abort()` 中止新闻后台同步让出资源。

### UI / 任务栈

- UI 基于 LVGL；大号时钟、图片、曲线用 LVGL Canvas 自定义绘制；优先局部刷新。
- ⚠️ UI 任务栈只有 8KB。**大结构不要放栈上**：新闻 `NewsCategory` 快照含简介时约 7.3KB，
  曾直接打爆栈导致「进新闻页软重启」。现在快照放 PSRAM BSS 静态双缓冲
  （`s_ui_snap` / `s_input_snap`），简介池化到每分类独立 PSRAM 池（`news_item_intro()` 按需取单条）。
- 局刷区域、裁剪窗口、擦除底色（选中行黑底白字要用黑底擦）改 UI 时留意，历史上都踩过。
- 隐藏页不再绘制；静态页无事件暂停周期绘制。
- 字库：`book_font` 双实例——正文实例 `s_body` 可随阅读字体切换，UI 实例 `s_ui` 锁死
  `fusion_pixel_12.bin`。菜单/面板/标题/底栏等 UI 文本必须走 `*_ui_*` 接口，
  曾因误用正文实例导致「设置字体跟着阅读正文变」。全 CJK 字库放 TF 卡运行时载入。

### 依赖方向守卫

- `main/game/engine_api.h` 是引擎层对上层的**唯一门面**，由 `tools/check_deps.py` 在构建期校验；
  UI 与输入层**不得直连** `game/` 子头。新增跨模块引用前先过这个守卫。
- 新增源文件必须加进 `main/CMakeLists.txt` 的 `SRCS`（新增新闻/阅读模块时都踩过漏加）。
- 加辅助页要同步 `kAuxPageRootCount` 的 `static_assert`（曾 7→8）。

### 存储 / TF 卡

- 卡需 FAT32；SDMMC **1-bit**（`width=1`，D1/D2 未接），挂 `/sdcard`。
  CD 脚接地、CS 未焊接，**不能 GPIO 判插卡，也不能走 sdspi 模式**。
- 路径：`/sdcard/rom/gb`（ROM）、`/sdcard/book`（书）、`/sdcard/font`（字库）、
  `/sdcard/music`（音频）、`/sdcard/news`（新闻缓存）。
- NVS 存配置、状态、进度、音量等；自定义资源在独立 assets 分区。

---

## 6. 各模块要点

- **天气时钟**：常驻兜底页，两个子页（时间日历 / 天气预报）。天气源和风天气或 Open-Meteo
  二选一、不混用；不开和风 Key 走 Open-Meteo（显示 US AQI）。城市默认成都，可手动指定，
  没填则走 IP 定位。数据带本地缓存，短时失败不清空。
- **番茄钟**：25/5/15，到点自动进下一阶段；今日番茄数/累计专注/中断次数写 NVS，
  断电保留、跨天清零当日数。双击重置回第 1 节 25:00，不清统计。
- **游戏**：Peanut-GB + minigb_apu，ROM ≤64 个、单个 ≤4MB、上传单次 ≤1300 KiB、
  文件名 ≤96 字节（UTF-8）。电池存档 `<rom名>.sav`，**只在暂停和退出时落盘**，
  不暂停直接断电丢进度。音量只能游戏外调、下次启动生效。
- **阅读**：TXT 自动识别编码；EPUB 按 OPF spine 抽纯文字（≤4MB）。章节流式载入
  （不再整本进 PSRAM），进度/书签用**全局字节锚点**。一屏 6 本，目录/书签/字体三页签共用弹层。
- **音乐**：播放 `/music`，退出页不停播（后台继续）。歌词同名 `.lrc`，**当前句 + 下一句**
  两行，当前句反白高亮。B 长按 800ms 停播释放音频资源。
- **新闻**：rebang.today 四分类（综合/科技/新闻/财经）各前 10 条，缓存 `/sdcard/news/`，
  首行是同步时间。TOP10 前三不显示热度条。手动刷新会拉起 Wi-Fi，同步完按空闲策略关闭。
  ⚠️ **购物分栏已暂时禁用**：`kNewsDealsEnabled = false`（`news_store.h`），
  `kNewsCategoryCount = 4`，但 `kNewsCategorySlotCount = 5` 保留数组槽位，
  解析代码 / 慢慢买常量 / `gbk_to_utf8()` 转码全部保留，UI `kTabs` 保留第 5 项占位。
  恢复只需把开关改回 true、并把 `sync_task()` 的 `kSyncOrder` 恢复含购物项。
- **文件服务**：设置页启动，局域网浏览器管理 TF 卡（上传/下载/改名/删除/新建），
  内置 TTF/OTF→FPX1 字体转换。启动期间 Wi-Fi 常驻，退出恢复省电。
  用 `file_service_engaged_load()`（active || start_requested）控制弹窗/按键/停机策略，
  别只用 active（请求后到真正激活期间零反馈）。

### 网络共性坑

- HTTP 客户端支持浏览器 UA（反爬）、最多 3 次重定向跟随、
  `ESP_ERR_HTTP_INCOMPLETE_DATA`（chunked 断流）重建连接重试。
  再遇到「抓到字节但解析 0 条」，先查这三处和数据格式/编码（gb2312 需转码）。
- 缓存被空记录污染过：解析时标题为空要 `return false`，加载缓存时跳过空标题行。
- 设备默认空闲即关射频；需要联网的同步任务自管射频生命周期
  （`NetworkAwakeLockGuard` + `start_wifi_radio` + 结束时 `request_wifi_radio_stop_when_idle`），
  不要直接 `esp_wifi_stop`（会打断并发同步窗口）。

---

## 7. 文档同步约定（用户明确要求）

改功能时按下面成对更新，**不要只改一份**：

- 用户可见行为变化 → `docs/User_zh.md` 与 `docs/User.md`（以及对应的详细版）同步。
- 公开项目介绍变化 → `README.md` 与 `README_EN.md` 同步（功能、链接、许可一致）。
  目前语言切换行只保留简体中文 + English，繁中/日文文件仍在但不从首页链接。
- 屏幕表述统一「反射式液晶屏（RLCD）/ 反射屏，靠环境光显像、无需背光、断电即消失」，
  **禁止电子纸 / 墨水屏 / 断电保像**（见 §1）。
- 中文写作风格（README / 手册 / 日志）：小节标题不加 01/02 编号；避免冒号、
  破折号、双引号，需要引用用「」；不写不存在的虚拟例子。
- 用户手册定位是「简易手册」，不要照搬 README。

---

## 8. 避坑清单（速查，动手前扫一遍）

| # | 坑 | 正确做法 |
|---|---|---|
| 1 | 手动 source `~/esp/esp-idf`（5.5.6、子模块空）缺 `libcore.a` | 只用 `idfenv.sh`（§2） |
| 2 | 构建目录用 `RLCD_CLOCK/build` | 用 `<WS>/build-game` |
| 3 | `flash.sh` 少了 `-C` 报 CMakeLists not found | 脚本已显式 `-C`，别删 |
| 4 | `git push` 走代理 502 / Empty reply | 绕代理前缀；抖动就重试 |
| 5 | 没 `gh`/`brew` 想建 Release | 钥匙串 PAT + REST API（§3） |
| 6 | `sdkconfig`/`dependencies.lock` 被污染 | `git checkout --` 恢复，别动子模块 |
| 7 | 子页面只刷左半边 | DMA 逐块动态降级 + barrier（§5），别只在入口判一次 |
| 8 | 进新闻页软重启 | 大结构放 PSRAM BSS，别放 8KB UI 栈 |
| 9 | 先音乐后游戏卡住 | 大块优先 + ready 门闸 + yield 同步让出（§5） |
| 10 | 主菜单连按误进游戏 | KEY 长按进模块，别改回双击 |
| 11 | 长进入模块马上弹回主页 | 保留吞释放标志 |
| 12 | 文档写「断电保像 / 电子纸 / 墨水屏」 | 改「断电即消失的反射屏」（§1、§7） |
| 13 | 加源文件没进 CMakeLists | 同步 `main/CMakeLists.txt` 的 SRCS |
| 14 | 加辅助页漏改 static_assert | 同步 `kAuxPageRootCount` |
| 15 | UI 字体跟着阅读正文变 | UI 文本走 `*_ui_*` 实例 |
| 16 | 时间抖动做灰度 | 只用空间抖动，图案每帧固定 |
| 17 | 灰度密度均分 | 用 `{16,12,4,0}` 按 DMG 相对亮度 |
| 18 | 缓存空记录污染 | 解析/加载跳过空标题 |
| 19 | app bin 刷到 0x0 / 改 Release 资产名 | app 烧 0x20000，资产名不动 |
| 20 | 只改中/英其中一份文档 | README、用户手册成对同步 |

---

## 9. 提交前自检

- [ ] 用 `idfenv.sh` 编译 0 错 0 警；运行逻辑改动补测试或实机验证步骤。
- [ ] `git diff` 无 `sdkconfig` / `dependencies.lock` / 构建产物 / 二进制混入。
- [ ] 新增源文件已进 CMakeLists；依赖方向过 `check_deps.py`。
- [ ] 按键 / UI / NVS / 分区 / 资源格式若被改动，评估兼容性并说明。
- [ ] 文档成对同步；屏幕表述无「电子纸 / 断电保像」。
- [ ] 日志与提交不含 Wi-Fi 密码、API Key、API Host、Token、私钥、本机绝对路径、私有地址。
- [ ] commit 信息简明，PR 说明背景 / 改动 / 影响 / 验证 / 剩余风险。
- [ ] 更多贡献规范见 `CONTRIBUTING.md`，安全见 `SECURITY.md`，许可见 `LICENSE`。
