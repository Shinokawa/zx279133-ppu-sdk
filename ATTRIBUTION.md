# 致谢与来源

## 上游项目

- [fxfall/ZWRT](https://github.com/fxfall/ZWRT)（`next` 分支，基准提交 `5f586cd46c0ac3700f3b857de7b8a462a0e2f7c6`）：ZX279133 NPU/PPU 驱动、微码加载与运行时修补框架、驱动中的指令注释与 `zfp-*` 运行时微码程序（原 D-xx，如 D-10 改名为 `zfp-esp`）。`kernel/ppu-lab-debugfs.patch` 与 `kernel/ppu-user-slot.patch` 基于该驱动实现；社区微码 `mcode_intel.bin`（CRC32 `0xef1d7647`）由 `tools/fetch_firmware.sh` 直接从 ZWRT 下载。
- [ImmortalWrt](https://github.com/immortalwrt/immortalwrt) 与 [OpenWrt](https://github.com/openwrt/openwrt)：构建系统、目标平台基础设施与 initramfs/FIT 构建流程。
- 恩山论坛社区：SG350H 设备适配与启动经验。

## 本仓库内容

- 内核补丁与构建脚本：调试接口补丁（ABI 2，`kernel/ppu-lab-debugfs.patch`）、常驻用户程序补丁（user slot，`kernel/ppu-user-slot.patch`）、启动脚本 `kernel/ppu-user.init` 与镜像构建脚本。
- 纯 C 工具链（`ppu`）：汇编器/反汇编器（`as`/`dis`）、编译器（`cc`）、指令模拟器（`sim`）、程序测试（`test`）、活跃性分析（`liveness`）、常驻程序打包（`pack`）、板端调试 SDK（`lab`）、单步跟踪查看器（`trace-view`）、一致性测试（`conformance`）、串口与 TFTP 启动工具（`board`）。
- 指令集与硬件文档：指令编码与语义表、上下文与 metadata 映射、PC 区域布局、`cbr` 编码、报文基址与执行预算规则。
- 辅助脚本与打包：看门狗复位、VLAN 路由测试工具、微码下载脚本及 OpenWrt 软件包（`openwrt/ppu-tools/`）。

## 相关项目

- [cnjn/zx279133_npu](https://github.com/cnjn/zx279133_npu)：更早的独立项目，在中兴光猫原厂系统上进行了 NP 逆向，包含汇编器、原厂微码功能块地图、查表引擎等成果。`ppu dis --explain` 的反汇编参考注释（条件执行前缀、16 种比较、查表引擎、逻辑/移位、按字节搬运等指令格式）按其公开成果实现；这些格式未在本项目板子上验证，仅用于阅读反汇编，汇编器与 `ppuc` 不会生成这些写法。
