# 贡献指南 / Contributing Guide

## 中文

固件源码位于 `RLCD_CLOCK/`，文档与说明位于 `docs/`。请在对应目录提交修改；固件编译使用工作区的 `idfenv.sh` 封装脚本并输出到 `build-game/`。当前项目名为常亮桌面台 · ReflectDesk，上游网页上位机不随本分支提供。

感谢你愿意为常亮桌面台 · ReflectDesk 贡献代码、文档或测试。本项目是在上游 ESP32-S3 RLCD 4.2 天气时钟基础上扩展的多合一桌面终端，提交内容应围绕设备固件本身，并以稳定性、可验证性和向后兼容为优先。

### 开始之前

- 请先搜索现有 Issue，避免重复报告或重复实现。
- 缺陷报告请说明固件版本、硬件版本、复现步骤、预期结果和实际结果。
- 涉及崩溃、重启、联网、音频或显示异常时，请附经过脱敏的串口日志。
- 请勿在 Issue、Pull Request、评论、日志、截图或提交中公开 Wi-Fi 密码、QWeather API Key、API Host 私有配置、Token、NVS 镜像、设备私钥、本机绝对路径或私有服务地址。截图和串口日志也必须先检查并脱敏。
- 较大的功能、协议、分区、NVS 格式或 UI 变化，请先创建 Issue 说明目标、兼容性和验证方案，再开始实现。

### 开发环境

- 目标芯片：ESP32-S3。
- 推荐 ESP-IDF：`v5.5.3`。
- 固件编译使用工作区根目录的 `idfenv.sh` 封装脚本，它固定 Python 3.13 与 IDF `v5.5.3` 的独立环境，构建产物输出到工作区的 `build-game/`：

```bash
cd <工作区根目录>
./idfenv.sh bash -c 'cd esp32-gameboy/RLCD_CLOCK && idf.py -B <工作区根目录>/build-game build'
```

不要手动 `source ~/esp/esp-idf/export.sh` 再拼 PATH，本机该目录的 IDF 版本与子模块状态可能与项目不匹配。烧录用 `./flash.sh flash --port <串口>`，脚本会自动探测串口并显式指定工程目录。

请勿提交 `build/`、`.temp/`、`build-game/`、固件二进制、个人配置、密钥、编辑器缓存、串口采集文件或其它本地产物。

### 修改原则

- 一个 Pull Request 只处理一个清晰主题，避免同时混入无关重构。
- 不要夹带与目标功能无关的第三方依赖、生成代码、辅助脚本或跨模块修改。确需新增依赖时，请先在 Issue 中说明用途、来源、版本、许可证、固件体积影响和无法复用现有组件的原因；未经维护者确认，不要直接提交整套 vendored 依赖源码。
- 优先复用现有模块和接口；只有职责确实过重或边界混乱时才拆分，不为拆分而拆分。
- 不得无意改变现有 UI、交互、NVS 数据、分区表、资源格式或用户使用方式。
- 本分支不提供 OTA 在线升级，版本更新通过 GitHub Release 手动烧录；新增功能不应重新引入 OTA 链路。
- 用户可见功能发生变化时，请同步更新 `docs/User_zh.md` 和 `docs/User.md`。
- 公开项目介绍发生变化时，请同步更新中文 `README.md` 与英文 `README_EN.md`，并保持两份主页的功能、链接和许可说明一致。
- 新增日志不得输出完整凭据、鉴权头或用户隐私数据。

### 提交与 Pull Request

- 提交信息应简短说明修改目的。
- Pull Request 描述至少包含：问题背景、修改内容、影响范围、验证结果和剩余风险。
- 提交前检查变更文件清单，移除与本 PR 无关的依赖、临时文件、构建目录、二进制、固件清单和调试脚本；维护者会直接关闭范围失控或夹带大量无关文件的 PR。
- UI 修改请附截图；硬件相关修改请说明实机型号和测试条件。
- 至少确保 ESP-IDF 固件编译通过。涉及运行逻辑的修改还应补充可重复的测试或明确的实机验证步骤。
- 维护者可能要求缩小修改范围、补充测试或更新文档。审核通过前请不要把未验证的行为描述为已解决。

### 许可

提交贡献即表示你有权提供这些内容，并同意你的贡献按照仓库中适用于相应代码的许可条款发布。项目维护者原创部分的非商业限制不会覆盖第三方组件原许可证已经授予的权利。

## English

Firmware lives in `RLCD_CLOCK/` and documentation in `docs/`. Submit changes to the relevant directory; build firmware with the `idfenv.sh` wrapper in the workspace root, output to `build-game/`. The upstream web client is not shipped with this branch.

Thank you for contributing code, documentation, or tests to ReflectDesk, the always-on desktop terminal. This project extends the upstream ESP32-S3 RLCD 4.2 weather clock into an all-in-one desktop device. Contributions should focus on the device firmware and prioritize stability, verifiability, and backward compatibility.

### Before You Start

- Search existing issues before opening a new one.
- Bug reports should include the firmware version, hardware revision, reproduction steps, expected behavior, and actual behavior.
- For crashes, reboots, networking, audio, or display problems, attach sanitized serial logs.
- Never expose Wi-Fi passwords, QWeather API keys, private API Host configuration, tokens, NVS images, device private keys, absolute local paths, or private service endpoints in issues, pull requests, comments, logs, screenshots, or commits. Inspect and redact screenshots and serial logs before uploading them.
- For larger feature, protocol, partition, NVS format, or UI changes, open an issue first and describe the goal, compatibility impact, and validation plan.

### Development Environment

- Target chip: ESP32-S3.
- Recommended ESP-IDF version: `v5.5.3`.
- Build with the `idfenv.sh` wrapper in the workspace root. It pins Python 3.13 and an isolated IDF `v5.5.3` environment, and writes build output to `build-game/`:

```bash
cd <workspace root>
./idfenv.sh bash -c 'cd esp32-gameboy/RLCD_CLOCK && idf.py -B <workspace root>/build-game build'
```

Do not manually `source ~/esp/esp-idf/export.sh` and assemble PATH — that install may not match the project's IDF version and submodule state. Flash with `./flash.sh flash --port <port>`; the script auto-detects the port and passes the project directory explicitly.

Do not commit `build/`, `.temp/`, `build-game/`, firmware binaries, personal configuration, secrets, editor caches, serial captures, or other local artifacts.

### Change Guidelines

- Keep each pull request focused on one clear topic.
- Do not bundle unrelated third-party dependencies, generated code, helper scripts, or cross-module changes. If a new dependency is genuinely required, first document its purpose, source, version, license, firmware-size impact, and why existing components cannot be reused. Do not vendor an entire dependency tree without maintainer approval.
- Reuse existing modules and interfaces. Split code only when responsibilities are genuinely overloaded or unclear.
- Do not unintentionally change the current UI, interaction model, NVS data, partition table, resource format, or user workflow.
- This branch offers no OTA updating; updates are flashed manually from a GitHub Release. New features should not reintroduce an OTA path.
- Update both `docs/User_zh.md` and `docs/User.md` when user-visible behavior changes.
- Update both the Chinese `README.md` and English `README_EN.md` when the public project overview changes, keeping features, links, and licensing information aligned.
- New logs must never expose complete credentials, authorization headers, or private user data.

### Commits and Pull Requests

- Use concise commit messages that explain the purpose of the change.
- Pull request descriptions should cover the background, changes, affected scope, validation results, and remaining risks.
- Review the changed-file list before submission and remove unrelated dependencies, temporary files, build directories, binaries, firmware manifests, and debug helpers. Maintainers may close pull requests whose scope is uncontrolled or that include large amounts of unrelated material.
- Include screenshots for UI changes and describe the device and test conditions for hardware-related changes.
- At minimum, ensure the ESP-IDF firmware builds successfully. Runtime changes should also include repeatable tests or explicit device validation steps.
- Maintainers may request a smaller scope, more tests, or updated documentation. Do not claim an unverified behavior is fixed before review is complete.

### Licensing

By contributing, you confirm that you have the right to provide the contribution and agree that it may be distributed under the license terms applicable to the corresponding code in this repository. The non-commercial restriction on maintainer-owned original work does not override rights granted by third-party licenses.
