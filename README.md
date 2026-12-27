# 常亮桌面台 · ReflectDesk

> 一块常亮的反射屏，装下天气、时间、游戏、阅读、音乐和新闻。

**简体中文（当前）** · [English](README_EN.md)

ReflectDesk 跑在 **ESP32-S3** 和 **4.2 英寸反射式液晶屏（RLCD）**上，是一台长期摆在桌面的多合一终端。它把天气时钟、番茄钟、Game Boy 模拟器、电子书阅读器、音乐播放器和新闻看板塞进同一块 400×300 的单色屏，靠反射屏借环境光显像、无需背光的特性长时间常显，同时把 Wi-Fi、蓝牙、音频这些高功耗资源严格限制在"真正用到的那几秒"。它不像电子纸那样断电保像，画面靠持续的低功耗刷新维持，断电后即消失。

开机是卡片式主菜单，两排四列，实体键和蓝牙手柄都能操作。本分支不含 OTA 在线升级，版本更新请烧录 [Release](https://github.com/leosongyyy/ESP32-S3-RLCD-4.2-ReflectDesk/releases) 里的固件。

![主菜单界面](RLCD_CLOCK/tests/mainmenu_preview.png)

*这张图由 `RLCD_CLOCK/tests/mainmenu_preview.py` 用与固件相同的点阵和字体离线渲染，和实际显示一致。*

## 它和上游的关系

ReflectDesk 源自 [`wickenzh/ESP32-S3-RLCD-4.2`](https://github.com/wickenzh/ESP32-S3-RLCD-4.2)，原作者为 **wickenzh**，版权与许可归其所有，上游署名、许可证和链接均完整保留。原创部分的非商业使用限制见 [`LICENSE`](LICENSE)。

在这个基础上，本分支做的是"从一块屏幕到一台桌面终端"的扩展：

- **换了主页**，做成卡片式主菜单，8 张卡片把各个功能串起来。
- **天气时钟重做**，大字七段时钟按秒局刷，天气接入 Open-Meteo，中文用 TF 卡上的全量字库，不再受固件子集缺字限制。
- **新增五个工作页**：番茄钟、Game Boy 模拟器、阅读、音乐、新闻，都是能日常用的完整功能，不是占位。
- **新增浏览器文件服务**，可以直接在局域网里管理 TF 卡。
- **砍掉用不上的模块**（小智 AI 运行时、`weather_city_mcp`、发布工作流和网页构建脚本），给 app 分区腾地方。

当前版本 **v2.2**。支持的功能见下表，变更记录见 [Releases](https://github.com/leosongyyy/ESP32-S3-RLCD-4.2-ReflectDesk/releases)。

## 功能一览

| 模块 | 一句话 | 状态 |
|---|---|---|
| 天气时钟 | 七段大字时间 + 日历 + 联网天气，常驻兜底页 | 可用 |
| 番茄钟 | 25/5/15 经典节奏，当日统计断电保留 | 可用 |
| 游戏 | Game Boy 模拟器，蓝牙手柄，电池存档 | 可用 |
| 阅读 | TXT / EPUB 纯文字，目录、书签、全屏、离线朗读、按键选书 | 可用 |
| 音乐 | 播放 / 暂停 / 切歌，逐句歌词反白 | 可用 |
| 新闻 | 今日热榜四分类，走马灯标题 + 简介弹窗，gzip 自动同步 | 可用 |
| 文件服务 | 浏览器管理 TF 卡，上传 / 下载 / 改名 / 删除 | 可用 |
| 设置 | 页面开关、排序、配网、声音、蓝牙设备管理、系统 | 可用 |
| AI 助手 | Agent 状态与上下文占比，局域网会话详情，语音片段回话 | 可用 |

AI 助手页读取 PC 上的 Agent 状态服务（默认 `http://<PC-IP>:8791/status`）。其中 AI 状态视图显示上下文占比、会话标题与同步耗时，AI 助手视图只显示会话内容；PC 地址保存在设备 NVS 中，DHCP 变化后可从局域网侧更新。页面同时提供 HachimoDock 兼容的局域网服务，可接收会话快照，并在 Agent 回答结束时按标签随机播放 TF 卡 `/sdcard/voice/<tag>/` 下的语音片段。语音片段为 16 kHz 单声道 S16LE 裸流，固件不负责合成。

界面主要基于 **LVGL** 构建；大号时钟、图片、曲线用 LVGL Canvas 自定义绘制；底层 RLCD 驱动负责单色输出，优先局部刷新。

## 快速上手

- [简易用户手册](docs/User_zh.md) · [用户详细说明](docs/User_Detailed_zh.md)（刷机、配网、页面设置、故障处理）
- [贡献指南](CONTRIBUTING.md) · [安全政策](SECURITY.md)
- [AI agent 二次开发说明书](AGENTS.md)（架构约定、构建流程、踩坑清单，改代码前先读）
- [第三方开源许可](THIRD_PARTY_NOTICES.md) · [项目许可证](LICENSE)
- [最低功耗 Power Demo](docs/Power%20Demo/README.md) · [实机模拟预览](https://wickenzh.github.io/ESP32-S3-RLCD-4.2/#screens)

### 相关项目

- [微雪官方产品页](https://www.waveshare.com/product/esp32-s3-rlcd-4.2.htm) · [官方文档](https://docs.waveshare.com/ESP32-S3-RLCD-4.2)：开发板规格与硬件资料
- [上游在线上位机](https://wickenzh.github.io/ESP32-S3-RLCD-4.2/)：上游项目的配置资源、转换图片、校验烧录与串口日志工具（本分支不含其源码，固件使用自带的配网页与文件服务）
- [ESP32-S3-RLCD-4.2_UP](https://github.com/wickenzh/ESP32-S3-RLCD-4.2_UP)：上游 OTA 固件镜像仓库

## 主菜单与操作

开机进主菜单，400×300 单色画布，两排四列 8 张卡片，选中卡片加粗双线内框。顶部状态栏一行放日期时间、温湿度、Wi-Fi、蓝牙和电量；天气时钟卡片下方显示当天星期，逢节气追加节气名，例如「周三 春分」，跨天自动更新且只做局刷。游戏页和设置页只能从主菜单进，在其它页面左右切页时会自动跳过游戏页，不会误入。

### 实体键

| 场景 | 操作 | 效果 |
|---|---|---|
| 主菜单 | BOOT 单击 / 双击 | 右移一格 / 重新拉起蓝牙手柄 |
| 主菜单 | KEY 单击 / 长按 | 左移一格 / 进入当前选中模块 |
| 任意页 | BOOT + KEY 同按 | 回主菜单 |

> 单击要等双击窗口过去才结算，长按则用于"进入模块"，三者共用两个键，靠时长区分。

### 蓝牙手柄（全局）

除游戏运行页外，手柄在所有页面通用：

| 按键 | 效果 |
|---|---|
| LB + RB 同按 | 回主菜单（最高优先级，所有非游戏运行页生效） |
| 上 / 下 | 设置页组内上下移动，其它页切换工作页 |
| 左 / 右短按 | 设置页切换左栏分组，其它页切换工作页 |
| 左 / 右长按 | 切换工作页（设置页不触发） |
| A / B | 确认 / 返回；文件管理与 Wi-Fi 配网弹窗期间 B 键取消弹窗 |

手柄服务在所有页面常驻，切页不断连，离线满 5 分钟自动关闭省电；主菜单双击 BOOT 会重新拉起蓝牙，方便随时回连。设备跑 NimBLE Central：内置 HID 1.11 报告描述符解析，Hat 方向做运行时自校准以绕开厂商描述符不一致，绑定页要求连按三次同一个键防串键。

**多设备绑定**：设置 → 系统 →「蓝牙设备」可以扫描附近 BLE HID 手柄，绑定、切换、删除最多 6 台设备，并记住当前使用的那一台；以广播名作为跨开机身份，兼容每次上电换随机地址的手柄。页内 BOOT 短按下一行、KEY 短按确认/绑定/切换、BOOT 长按删除（5 秒内再长按确认）、KEY 长按返回设置，也可直接进入按键绑定页。当前只支持 BLE HID 手柄，经典蓝牙 A2DP 音箱暂不支持。

## 天气时钟

常驻兜底页，分「时间与日历」和「天气预报」两个子页。物理 BOOT 短按在两子页间切换，KEY 短按回主菜单，都不会切到其它工作页；手柄 B 或 LB+RB 同样返回。

- **时间与日历**：DSEG7 七段大字时分秒、月份日期卡、星期与农历、模拟表盘和当月月历。秒针和大字秒数按秒局刷。
- **天气预报**：当前天气与体感、最高最低、风力与 UV、24 小时逐时与五天预报，数据来自联网缓存；未联网显示占位符。

| 时间与日历 | 天气预报 |
|:---:|:---:|
| ![时间与日历](RLCD_CLOCK/tests/time_calendar_render_2x.png) | ![天气预报](RLCD_CLOCK/tests/time_calendar_weather_render_2x.png) |

两页都遵循"能局刷就不全屏"，隐藏页面不再绘制。天气源可选和风天气或 Open-Meteo，两者不自动混用；不开和风 Key 时走 Open-Meteo，显示 US AQI。城市可手动指定，默认四川成都。数据来自 [Open-Meteo](https://open-meteo.com/) / [CAMS](https://atmosphere.copernicus.eu/)，城市查询用 [GeoNames](https://www.geonames.org/)，公共服务仅限非商业用途。

## 番茄钟

经典 25 / 5 / 15 分钟节奏，倒计时按秒局刷，屏幕只在数字变化时更新。

| 阶段 | 时长 | 流转 |
|---|---|---|
| 专注 FOCUS | 25 分钟 | 一轮连续 4 节 |
| 短休 SHORT BREAK | 5 分钟 | 每完成一节专注后 |
| 长休 LONG BREAK | 15 分钟 | 第 4 节专注后，之后回到专注 |

到点自动进入下一阶段并开始计时，SESSION 记录第几节。今日番茄数、累计专注和中断次数写进 NVS，断电保留，跨天清零当日数。双击重置回到专注第 1 节的 25:00 并进入空闲，但统计不清零。主菜单的番茄钟卡实时显示当前模式时长和当日完成的方块数。

| 场景 | 操作 | 效果 |
|---|---|---|
| 番茄钟 | 手柄 A / BOOT 单击 | 开始 / 暂停 |
| 番茄钟 | 手柄 A 双击 / KEY 双击 | 重置 |
| 番茄钟 | 手柄方向键 / BOOT 双击 | 切换 MODE |
| 番茄钟 | 手柄 B / KEY 单击 / LB+RB | 回主菜单 |

![番茄钟界面](RLCD_CLOCK/tests/pomodoro_preview.png)

## 游戏

Game Boy 模拟器用 Peanut-GB 内核配 minigb_apu 出声，ROM 从 TF 卡读，支持蓝牙手柄、电池存档和 4 级灰度。

![游戏页机身侧栏布局](RLCD_CLOCK/tests/chrome_preview.png)

### 放 ROM

ROM 放 TF 卡根目录的 `rom/gb`（设备内为 `/sdcard/rom/gb`，首次进游戏页自动建目录）。卡需 FAT32，最多 64 个 ROM，单个上限 4MB，文件名支持中文（UTF-8）。不想拆卡可以从设置页启动文件服务，在同一局域网用浏览器把 ROM 传到 `rom/gb` 目录。配网页只负责联网配置，不再提供 ROM 上传入口。没插卡会提示"请插入 TF 卡"。

### 操作

| 场景 | 操作 | 效果 |
|---|---|---|
| ROM 列表 | BOOT 短按 / 手柄上下 | 在 4 行 ROM 与音量条间移动焦点 |
| ROM 列表 | KEY 短按 / 手柄 A、B | 开始游戏 / 调音量 |
| ROM 列表 | 手柄左右 | 音量减 / 加一档 |
| 游戏中 | 手柄按键 | A/B/十字键/START/SELECT 直接对应 |
| 游戏中 | 双键同按 600ms / 1.5s | 暂停 / 退出 |
| 游戏中 | LB + RB | 回主菜单 |
| 主菜单 | BOOT 双击 | 重新拉起蓝牙手柄 |

画面是 160×144 放大 2 倍到 320×288 居中，左右各留 40px 画成 Game Boy 机身侧栏，显示电量、时间、日期、手柄状态和音量。

### 4 级灰度

原机 4 级灰度，面板却只有纯黑白，靠**空间抖动**用面积换灰度。反射屏刷新慢，不能做时间抖动（逐帧交替图案会变成缓慢刺眼的闪烁并放大残影），所以图案每帧固定。默认 **4×4 Bayer 有序抖动**：在 160×144 原生分辨率上按 4×4 阈值矩阵决定每个像素黑白，再最近邻放大 2 倍，纹理细、过渡均匀。另有 2×2 空间 PWM 模式可换（像素画保真度更高）。灰度密度按 DMG 真实调色板的相对亮度取 `{16,12,4,0}`，不是均分，保住亮部层次。两种模式都不增加帧缓冲和 SPI 开销。

![4 级灰度抖动算法对比](RLCD_CLOCK/tests/dither_preview.png)

*左为 2×2 空间 PWM，右为 4×4 Bayer 有序抖动；当前默认是 Bayer。*

### 存档与音量

- **存档**：卡带 RAM 落盘为 `<rom名>.sav`，值真的变了才置脏，暂停和退出时写入，启动时读回。不暂停直接断电会丢上次落盘后的进度，这是电池存档的固有行为。
- **音量**：列表页底部音量条，静音 + 5 档（20/40/60/80/100），默认 80%，存 NVS。音量只能在游戏外调，下次启动游戏生效。

## 阅读

书库和正文共用一张 400x300 canvas，整屏直写像素 + 精确局刷。TXT 自动识别 UTF-8 / UTF-16(BOM) / GB2312-GBK；EPUB 解包后按 OPF spine 顺序抽 XHTML 正文，剥掉标签、脚本、样式和图片，只留文字（这块屏只做文字），实体会解码，没有 OPF 的简化 epub 按包内顺序回退。单本纯文字上限 4MB，两三百万字的长篇解包约需 3 到 4 秒。

![阅读页](RLCD_CLOCK/tests/reading_preview_12px.png)

- **书库**：一屏 6 本（2 列 3 行），按最近阅读排序，刚看的排最前。
- **正文**：每行约 26 个全角字，顶栏显示 `PAGE 当前 / 总页`，右栏是书签、目录、进度三键加竖进度条，底栏显示本次与累计时长、剩余页数。
- **目录**：打开时扫描章节标题（第X章/节/回/卷、卷一、序章、Chapter N 等），最多 600 条。
- **书签**：每本最多 8 个，按页号升序存 NVS。
- **全屏**：正文里 350ms 内连按两次 A，或按住 BOOT 800ms（弹层关着）切换。全屏时正文按 376px 宽、21 行重新分页，一屏多看近一倍的字，退出时用字节锚点接回原处。

![目录弹层](RLCD_CLOCK/tests/reading_panel_preview.png)

目录与书签共用一个弹层，左右切页签、上下选条目，A 跳转、B 关闭。不接手柄也能全程操作：弹层里长按 BOOT 就是加/删书签。BOOT 单击要等 350ms 双击窗口过去才执行，所以翻页比手柄略慢。

**离线朗读**：正文接入 LtVox 端侧 TTS（16 kHz 单声道，模型与权重随固件内置，完全不联网），页尾自动翻页连续朗读，再次长按 KEY 或手柄 START+SELECT 才停止；排版折行不会误加停顿，只按原文段落停顿，跨章跨页无缝接着读。退出/翻页/开弹层/切全屏会自动停播。

| 场景 | 操作 | 效果 |
|---|---|---|
| 书库 | KEY 单击 | 循环选下一本 |
| 书库 | KEY 长按 800ms | 回主菜单 |
| 书库 | BOOT 单击 | 打开选中的书 |
| 正文 | KEY 长按 800ms | 开始 / 停止离线朗读 |
| 正文 | 手柄 START + SELECT 同按 | 开始 / 停止离线朗读 |
| 正文 | KEY 单击 / 双击 | 回书库 / 打开目录弹层 |
| 正文 | BOOT 单击 / 双击 / 长按 | 下一页 / 上一页 / 全屏 |

数据和字库都在 TF 卡上，固件不内置书库内容：

```
/sdcard/book/*.txt                  正文，编码自动识别
/sdcard/book/*.epub                 zip 容器，按 OPF spine 抽纯文字
/sdcard/font/fusion_pixel_12.bin    12px 中文点阵字库
```

`book/` 为空时固件会写一本内置古文样例。阅读进度与累计时长按文件名哈希存 NVS，进度同时存页号和本页首行字节偏移，换字库或切全屏后也能回到原处。全 CJK 字库约 640KB 放不进 app 分区，所以放卡上运行时载入；文件缺失时回退到内置 16px 字库。生成方法见 `RLCD_CLOCK/tools/gen_sd_font.py`。

## 音乐

从主菜单进入，播放 TF 卡 `/music` 目录下的音频。退出页面不停播，歌在后台继续放，主菜单音乐卡显示 NOW PLAYING；暂停超过 5 分钟或歌单放完时播放器自己释放音频资源。

![音乐播放与歌词](RLCD_CLOCK/tests/music_preview_lrc.png)

歌词取同名 `.lrc` 文件，**当前句 + 下一句**两行显示，当前句黑底白字反白高亮，随播放进度自动切换，反射屏局刷不闪屏；没有歌词文件时歌词区留白。

| 场景 | 操作 | 效果 |
|---|---|---|
| 音乐 | BOOT 单击 / 双击 | 播放暂停 / 下一曲 |
| 音乐 | KEY 单击 / 手柄 B 短按 | 回主菜单（不停播） |
| 音乐 | 手柄 A | 播放 / 暂停 |
| 音乐 | 手柄左右 / 上下 | 上下曲 / 音量 |
| 音乐 | 手柄 START / SELECT | 循环模式 / 随机播放 |
| 音乐 | 手柄 B 长按 800ms | 停播并释放音频资源 |

BOOT 单击要等双击窗口（300ms）过去才生效，双击第二下按下时立即切歌，不会先误触发播放暂停。

## 新闻

从主菜单进入，数据来自 rebang.today，综合 / 科技 / 新闻 / 财经四个分类各取今日前 10 条。首次进页加载 TF 卡缓存并在联网时自动同步一次，断网回读缓存。

![新闻页](RLCD_CLOCK/tests/news_preview.png)

左侧是新闻列表（选中行反白，标题过长时走马灯局刷显示完整），右侧是 TOP 10 热度榜。点标题弹窗看简介，再点关闭。购物分栏已暂时收起，解析代码保留在源码里，后续可再放开。

| 场景 | 操作 | 效果 |
|---|---|---|
| 新闻 | 手柄 ◀ / ▶ | 切换分类页签 |
| 新闻 | 手柄 ▲ / ▼ | 上下浏览 |
| 新闻 | 手柄 A / BOOT 单击 | 弹窗看简介 / 关闭 |
| 新闻 | 手柄 START / BOOT 双击 | 刷新数据 |
| 新闻 | KEY 单击 / 双击 | 下一条 / 下一分类 |
| 新闻 | KEY 长按 | 回主菜单 |

缓存写在 TF 卡 `/sdcard/news/`，首行是同步时间。手动刷新会拉起 Wi-Fi，同步完按空闲策略自动关闭。抓取走 gzip（单页约 1.1MB 压到 60KB）与软件 AES，四分类一轮约 8 秒；离开新闻页会立刻中止后台同步并释放 2MB 抓页缓冲与 TLS 会话。

## AI 助手

从主菜单进入 AI 助手页，它有两种视图，用 A / KEY 单击切换。

**AI 状态视图**显示 PC 上 Agent 的当前状态、上下文占比进度条、会话标题、同步时间和 HTTP 往返耗时。数据来自 PC 状态服务的 `GET /status`，仓库里的 `tools/agent-status-server/server.py` 就是这样一个服务，只读 `~/.workbuddy/workbuddy.db`，不修改任何会话数据。设备把服务地址存在 NVS 里，出厂默认是 `http://192.168.31.91:8791/status`，PC 的 IP 变化后可从局域网侧更新，不必重烧固件。停留页面时每 5 秒同步一次，BOOT 单击立即同步。

![AI 状态视图](RLCD_CLOCK/tests/ai_preview_a.png)

**AI 助手视图**只画会话内容，气泡来自局域网推来的快照。状态、上下文占比和项目名不会混进这个视图，它们只在 AI 状态视图里出现。这个视图还会在底部显示 MIC 状态条，当前语音输入通道尚未接入。

![AI 助手视图](RLCD_CLOCK/tests/ai_preview_detail.png)

| 场景 | 操作 | 效果 |
|---|---|---|
| AI 助手页 | 手柄 A / KEY 单击 | 在 AI 状态视图与 AI 助手视图之间切换 |
| AI 助手页 | BOOT 单击 | 立即同步一次 PC 状态 |
| AI 助手页 | BOOT 双击 | 解除本机局域网配对密钥，允许重新配对 |
| AI 助手页 | 手柄 B / KEY 长按 | 回主菜单 |

### 局域网联动

进入 AI 助手页会拉起 HachimoDock 兼容的局域网服务，离开页面即停止并归还射频。它使用 TCP 29461，支持 PROBE、SNAPSHOT、SRP-6a 配对、DEVICE_STATUS、RTC 握手和按键邮箱。配对密钥保存在本机，BOOT 双击可解除。

- **mode 2** 推会话快照，设备解析 `source` / `status` / `speech`，在 AI 助手视图显示对话气泡。顶层的键是严格校验的，多一个键都会被拒。
- **mode 30** 触发语音回话，body 是标签串。设备按标签随机挑一条 TF 卡上的片段播出，回执带 `ok` / `err` / `clips`。
- **mode 31** 设置 PC 状态服务地址，写进 NVS 持久化。
- mode 6 的状态回执额外带 `rtcErr` / `vclErr` / `vclBusy` / `statusUrl`，可从局域网读失败原因。

### 语音片段

常见回话预生成后放在 TF 卡 `/sdcard/voice/<标签>/`，格式是 16 kHz 单声道 S16LE 裸流，固件不负责合成。内置九个标签，`greet`、`ack`、`wait`、`done`、`fail`、`ask`、`note`、`bye` 和 `default`，同标签内随机挑选，同一句话不会每次都是同一段录音。播放走和提示音相同的链路，会先让后台音乐退出，带预热静音和淡入淡出，音量跟随提示音设置。

局域网服务目前只在 AI 助手页停留期间开启，离开页面后快照推送和语音触发都会断开。

### PC 桥服务

仓库 `tools/bridge/` 放的是 PC 侧桥服务，把本机 `/status` 服务、mode 2 快照推送、mode 31 地址写入和 Agent 结束时的 mode 30 语音触发合成一个常驻进程，并附 launchd 开机自启模板。它只读本机 Agent 状态、转发语音标签，不含本地大模型，音频合成由火山 TTS 在 PC 侧完成。用法见 `tools/bridge/README.md`。

## 文件服务

设置页里启动文件服务后，同一局域网用浏览器直接管理 TF 卡：上传（带进度和速度）、下载、改名、删除（文件夹连同内容递归删除）、新建文件夹。启动期间 Wi-Fi 常驻，退出后恢复省电；启动会弹窗提示连接地址。服务内置字体转换，可把浏览器上传的 TTF/OTF 逐字栅格化成设备 FPX1 字库并送到 `/sdcard/font/`，供阅读页即选即用。

![配网提示弹窗](RLCD_CLOCK/tests/setup_dialog_preview.png)

## 配置与联网

首次使用通过设备配网页完成：打开配网页后先看到「附近的 Wi-Fi」列表，点选填入主 Wi-Fi；支持主 Wi-Fi 和可选备用 Wi-Fi，主网络连续不可用时切备用；联网天气需要和风 Key 与账号专属 API Host，只填 Wi-Fi、天气栏留空会自动切到免密钥的 Open-Meteo；城市可手动指定，默认成都；不配 Wi-Fi 可填本地时间进入离线模式。填完点标题栏右下角的「保存并连接」，成功后配网弹窗会自动关闭。配网页不提供 ROM 上传，ROM 走文件服务页。

设备联网按需执行：天气按整点和缺数据补拉，每日文字单独获取，NTP 在启动和校时点运行，网络检测与手动同步只在主动操作时跑。天气与每日文字用本地缓存，短时失败不清空已有内容，重试受次数和退避限制，避免 Wi-Fi 反复上电。离线、低电量和配网期间会拦截不合适的后台联网任务。提醒方面支持整点提醒、全天提醒和多档音量；闹钟与番茄钟状态独立，并对相同触发时刻做冲突保护。

## 低功耗设计

这台设备面向长期摆放，设计重点是"信息始终可读的前提下尽量少干活"：

- 启用 ESP-IDF 动态电源管理和 FreeRTOS Tickless Idle，CPU 在负载允许时从 240MHz 降到 40MHz，空闲进 Light Sleep；联网和音频靠 PM Lock 临时保持性能。
- 秒级页面局刷，静态页面无事件时暂停周期绘制。
- 温湿度、电池和历史采样按运行时段和充电状态调度；天气、每日文字、NTP 错峰执行，避免启动阶段集中占内存和 Wi-Fi。
- 音频结束即释放 Codec；游戏音频只在游戏页运行，采样率固定 32kHz；蓝牙手柄离线 5 分钟后关闭。
- TF 卡只在进游戏页、看新闻或上传 ROM 时访问；Wi-Fi 图标与无线电实际状态一致，方便观察高功耗网络是否还在跑。
- 低电量模式进入极简显示并禁止高功耗操作。

`docs/Power Demo/` 是独立实验工程，验证保留屏幕、分钟级唤醒和最小外设条件下的功耗边界，不参与正式固件构建。

## 硬件与软件

- 开发板：[Waveshare ESP32-S3-RLCD-4.2](https://www.waveshare.com/product/esp32-s3-rlcd-4.2.htm)
- 主控：ESP32-S3-WROOM-1-N16R8，16MB Flash、8MB PSRAM（Octal 80MHz）
- 显示：4.2 英寸 400 × 300 反射式液晶屏（RLCD），单色 1bpp，靠环境光显像、无需背光，画面靠持续刷新维持，断电即消失（不同于电子纸的断电保像）
- 存储：板载 TF 卡槽（SDMMC 1-bit）；NVS 存配置和状态，独立资源分区存可更新素材
- 外设：RTC、温湿度传感器、电池 ADC、两个实体按键；ES8311 Codec + 功放 + 扬声器 + 麦克风
- 网络：Wi-Fi（配网、天气、文件服务、ROM 上传）与 BLE（NimBLE Central/Observer，最多 1 路连接）
- 框架：ESP-IDF `v5.5.3`；GUI：LVGL `v8.4.0`；音频编解码：`esp_audio_codec` `v2.4.1`

## 源码结构

```
RLCD_CLOCK/
├─ main/
│  ├─ ui/          主菜单、天气钟、番茄钟、游戏、阅读、音乐、新闻、设置各页
│  ├─ news/        新闻抓取、解析、TF 卡缓存与后台同步（news_store）
│  ├─ game/        Game Boy 模拟器：内核/适配、渲染、ROM 存档、音频、手柄 HID/BLE、生命周期
│  ├─ book/        TXT / EPUB 解析与分页
│  ├─ music/       播放器与歌词
│  ├─ network/     配网、天气、文件服务、ROM 上传、HTTP 客户端
│  ├─ audio/       音频门、提示音、Codec 管理
│  ├─ input/       实体键与手柄输入、全局导航
│  ├─ core/        任务编排、元数据、运行时健康
│  └─ assets/      点阵字库与图标
├─ components/     板级支持、显示驱动、音频、minigb_apu 等第三方组件
├─ simulator/      SDL 页面预览生成器
├─ tests/          主机端单测与离线界面预览（生成本文档各配图）
└─ tools/          字库 / 图标生成、依赖方向守卫
```

`main/game/engine_api.h` 是引擎层对上层的唯一门面，由 `tools/check_deps.py` 在构建期校验依赖方向，UI 与输入层不得直连 `game/` 子头。配图由 `tests/` 下同名脚本离线渲染，和固件共用字体与图标点阵，保证文档与显示一致。

## 构建与烧录

```bash
cd RLCD_CLOCK
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/cu.usbmodem21101 flash monitor
```

首次构建由 ESP-IDF 组件管理器按 `dependencies.lock` 拉取依赖（LVGL、esp_audio_codec 等）到 `RLCD_CLOCK/managed_components/`，该目录不入库、需要联网。

固件以 GitHub Release 发布。**推荐直接烧录合并好的单文件镜像 `ReflectDesk_v2.2.bin` 到 `0x0`**，不用再填四个偏移，避免首次刷机填错进不了配网：

```bash
esptool.py --chip esp32s3 -p /dev/cu.usbmodem21101 -b 460800 \
  --before default_reset --after hard_reset write_flash 0x0 ReflectDesk_v2.2.bin
```

首次刷机或需要清空配置时，先全擦除再烧录：

```bash
esptool.py --chip esp32s3 -p /dev/cu.usbmodem21101 erase_flash
esptool.py --chip esp32s3 -p /dev/cu.usbmodem21101 -b 460800 \
  --before default_reset --after hard_reset write_flash 0x0 ReflectDesk_v2.2.bin
```

Release 里另外保留四个分体产物（`bootloader.bin` / `partition-table.bin` / `ota_data_initial.bin` / `weather_clock.bin`），供只需升级 app 的场景按各自偏移烧写。已有设备升级可只烧 `0x20000` 的 `weather_clock.bin`。本分支不提供 OTA。app 分区 12MiB，v2.2 固件约 7.73MiB，剩余约 4.27MiB（36%）。

v2.1 把各模块的临时任务栈（EPUB 解析、游戏模拟器与音频、音乐、AI 状态、LAN 服务、新闻同步）统一迁到 PSRAM 静态栈，并在切换模块时回收上一模块的瞬时资源，避免反复进出新闻/阅读/游戏/音乐后出现内存不足。v2.2 新增设置页「蓝牙设备」多设备绑定管理与手柄导航/弹窗取消改进（详见「蓝牙手柄」一节）。

## 已知问题

- 游戏音量只能在游戏外调，下次启动游戏才生效。
- 游戏存档只在暂停和退出时落盘，不暂停直接断电会丢进度。
- ROM 上传单次上限 1300 KiB，更大的 ROM 请直接拷到 TF 卡。
- EPUB 解包纯文字上限 4MB，超限截断；大书打开有 3 到 4 秒无响应。
- AI 助手页只在页面停留期间启用局域网服务，离开页面后语音触发与快照推送会断开。

## 开源来源与许可

Game Boy 模拟器用到以下第三方项目，均为 MIT License，许可文本随源码保留：

- [`Peanut-GB`](https://github.com/deltabeard/Peanut-GB)（`main/game/peanut_gb.h`），Copyright (c) 2018-2023 Mahyar Koshkouei
- [`minigb_apu`](https://github.com/deltabeard/minigb_apu)（`components/minigb_apu/`），Copyright (c) 2019 Mahyar Koshkouei、Copyright (c) 2017 Alex Baines，基于 [MiniGBS](https://github.com/baines/MiniGBS)

上游的小智 AI 页面基于 [`78/xiaozhi-esp32`](https://github.com/78/xiaozhi-esp32) 移植，本分支已移除其页面与源码，MIT 版权声明和免责声明仍保留在 [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md)。

## 贡献与安全

提交 Issue 或 PR 前请读 [贡献指南](CONTRIBUTING.md) 和 [安全政策](SECURITY.md)。请勿在 Issue、日志、截图或提交里公开 Wi-Fi 密码、QWeather API Key、API Host、Token、NVS 镜像、设备私钥、本机绝对路径或私有服务地址。

## 使用限制

本项目仅供个人学习、研究、评估等非商业用途，**严禁商用**。未经项目所有者书面许可，不得将维护者拥有版权的原创部分用于商业产品、付费服务、批量销售、转售或营利性分发。第三方组件仍遵循各自原始许可证，详见 [`LICENSE`](LICENSE)。
