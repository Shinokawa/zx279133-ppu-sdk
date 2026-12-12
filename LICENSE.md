# 许可证

本仓库按组件采用以下许可证，全文见 [LICENSES/](LICENSES/)：

- [LICENSES/MIT.txt](LICENSES/MIT.txt)（`Copyright (c) 2026 zx279133-ppu-sdk contributors`）
- [LICENSES/GPL-2.0-only.txt](LICENSES/GPL-2.0-only.txt)
- [LICENSES/CC-BY-4.0.txt](LICENSES/CC-BY-4.0.txt)

| 路径 | 许可证 | 说明 |
| --- | --- | --- |
| `src/`、`include/`、`Makefile`、`openwrt/`、`tools/`、`kernel/build_ppu_lab_image.sh`、`kernel/build_ppu_user_image.sh`、`kernel/ppu-user.init`、`kernel/lab.config` | MIT | 原创代码、软件包与构建/辅助脚本 |
| `data/`（`data/annotations.json` 除外）、`examples/`、`tests/`（`tests/fixtures/upstream/` 除外） | MIT | 原创数据、示例与测试 |
| `kernel/ppu-lab-debugfs.patch`、`kernel/ppu-user-slot.patch` | GPL-2.0-only | 基于上游 GPL-2.0-only 驱动的补丁 |
| `data/annotations.json`、`tests/fixtures/upstream/` | GPL-2.0-only | 提取或重建自 ZWRT 上游内核补丁 |
| `README.md`、`ATTRIBUTION.md`、`LICENSE.md`、`docs/` | CC-BY-4.0 | 文档 |

仓库不包含微码二进制、OEM 文件或构建镜像。
