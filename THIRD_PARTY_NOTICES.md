# 第三方开源许可说明 / Third-Party Open-Source Notices

本文件记录本项目中需要明确保留的第三方开源来源与许可。各第三方组件仍分别受其原始许可证约束，本项目自己的许可证不会覆盖这些条款。许可文本随对应源码目录一并保留。

This file records third-party open-source origins and license notices that must remain with this project. Each third-party component remains governed by its own license; the project license does not override those terms. License texts are kept alongside their respective source directories.

## Game Boy 模拟器

### Peanut-GB

- 上游项目 / Upstream: [https://github.com/deltabeard/Peanut-GB](https://github.com/deltabeard/Peanut-GB)
- 源码 / Source: `RLCD_CLOCK/main/game/peanut_gb.h`
- 许可证 / License: MIT License
- 版权 / Copyright: Copyright (c) 2018-2023 Mahyar Koshkouei

### minigb_apu

- 上游项目 / Upstream: [https://github.com/deltabeard/minigb_apu](https://github.com/deltabeard/minigb_apu)，基于 [MiniGBS](https://github.com/baines/MiniGBS)
- 源码 / Source: `RLCD_CLOCK/components/minigb_apu/`
- 许可证 / License: MIT License
- 版权 / Copyright: Copyright (c) 2019 Mahyar Koshkouei、Copyright (c) 2017 Alex Baines

## xiaozhi-esp32（已移除 / removed）

小智 AI 页面源自上游项目，本分支已移除其页面与源码。依据 MIT License，仍保留以下版权声明、许可文本和免责声明。

The Xiaozhi AI page originated from the upstream project; this branch has removed its page and source. The following copyright notice, license text, and disclaimer are retained as required by the MIT License.

- 上游项目 / Upstream: [https://github.com/78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)
- 移植基线 / Porting baseline: [7b190b78e4f8dfef14126f6cd478c134b3cd3cd8](https://github.com/78/xiaozhi-esp32/commit/7b190b78e4f8dfef14126f6cd478c134b3cd3cd8)
- 许可证 / License: MIT License

```text
MIT License

Copyright (c) 2025 Shenzhen Xinzhi Future Technology Co., Ltd.
Copyright (c) 2025 Project Contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## 其它第三方组件

ESP-IDF、LVGL、esp_audio_codec、SensorLib、esp_codec_dev 等组件由其各自的许可证约束，许可文本随对应源码或 `managed_components/` 目录保留。项目自己的非商业许可仅适用于维护者拥有的原创部分，不覆盖第三方许可证已授予的权利。

ESP-IDF, LVGL, esp_audio_codec, SensorLib, esp_codec_dev and other components are governed by their own licenses, with license texts kept alongside their source or in `managed_components/`. The project's non-commercial license applies only to maintainer-owned original work and does not override rights granted by third-party licenses.
