# zx279133-ppu-sdk

中兴 ZX279133 NPU（PPU 微引擎）的开源微码工具链。纯 C11 实现，无第三方依赖，编出单一命令 `ppu`，提供汇编/反汇编、类 C 编译器（`ppuc`）、模拟器、板上调试与常驻程序打包工具。参考硬件为 STAR SG350H（[fxfall/ZWRT](https://github.com/fxfall/ZWRT) `next`）。

## 使用

需要 C 编译器（`gcc` 或 `clang`）和 `make`：

```sh
make
make test
./ppu as examples/asm/pcp_mark.asm
./ppu cc examples/ppuc/proto_trap.c --emit-asm
```

`make install PREFIX=/usr/local` 可安装到系统目录；OpenWrt 软件包见 [openwrt/ppu-tools/Makefile](openwrt/ppu-tools/Makefile)。

## 文档

- 上手、板上运行与部署：[docs/TUTORIAL.md](docs/TUTORIAL.md)
- 指令集与硬件：[docs/ISA.md](docs/ISA.md)、[docs/HARDWARE.md](docs/HARDWARE.md)
- 汇编、`ppuc` 与运行时：[docs/ASSEMBLY.md](docs/ASSEMBLY.md)、[docs/PPUC.md](docs/PPUC.md)、[docs/RUNTIME.md](docs/RUNTIME.md)
- 示例、测试与限制：[docs/EXAMPLES.md](docs/EXAMPLES.md)、[docs/CONFORMANCE.md](docs/CONFORMANCE.md)、[docs/LIMITATIONS.md](docs/LIMITATIONS.md)

许可与致谢见 [LICENSE.md](LICENSE.md) 与 [ATTRIBUTION.md](ATTRIBUTION.md)。
