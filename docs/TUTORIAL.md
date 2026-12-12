# 使用教程

以下命令默认在仓库根目录执行（使用编译出的 `./ppu`；执行 `make install PREFIX=/usr/local` 后可直接使用 `ppu`）。

## 编译与离线试用

需要 C 编译器（`gcc` 或 `clang`）和 `make`。编译工具链、下载社区微码并运行离线测试：

```sh
make
sh tools/fetch_firmware.sh          # 下载到 firmware/community-mcode_intel.bin 并校验 SHA-256
make test
./ppu as examples/asm/pcp_mark.asm
./ppu cc examples/ppuc/proto_trap.c --emit-asm
./ppu dis --container firmware/community-mcode_intel.bin --start 930 --count 8 --format asm --explain
./ppu sim examples/ppuc/port_drop.c --hook 935 \
    --packet 45000000000000004011000000000000000000000000a1740000000000000000
./ppu test tests/programs/*.test
./ppu trace-view tests/fixtures/traces/trace-561-64.txt
```

`ppu dis` 加上 `--explain`（仅 `--format asm` 可用）会在 `.word`、部分支持的指令和 `call` 行后附带 `ref: ...` 参考解读注释（见 [ASSEMBLY.md](ASSEMBLY.md)）。未下载社区微码时，`make test` 中依赖微码文件的整份微码往返与活跃性比对会自动跳过。

安装到系统目录：

```sh
make install PREFIX=/usr/local      # 安装 bin/ppu 与 share/ppu/ 数据
```

也可使用 `openwrt/ppu-tools/Makefile` 将工具链编进 ZWRT，在路由器上直接运行 `ppu`。

## 硬件连接

准备 STAR SG350H、USB 转 TTL 串口（115200 8N1）以及一根网线连接主机与板子 LAN 口（如 LAN2）。主机网卡配静态 IP `192.168.1.3/24`，开发板默认为 `192.168.1.1`。

实验镜像从内存启动，不写 NAND，断电后恢复板载原系统。

## 构建实验镜像

在可编译 OpenWrt/ImmortalWrt 的 Linux 环境中执行：

```sh
git clone -b next https://github.com/fxfall/ZWRT.git ~/ZWRT
git -C ~/ZWRT checkout 5f586cd46c0ac3700f3b857de7b8a462a0e2f7c6
bash kernel/build_ppu_lab_image.sh ~/ZWRT
```

如需使用其他提交，设置 `SG350H_ZWRT_REF=<完整提交号>`。脚本会装入 `kernel/ppu-lab-debugfs.patch` 与 `kernel/lab.config`（调试补丁与常驻用户程序补丁二选一，脚本会自动清理另一补丁），构建产物位于：

```text
bin/targets/zte/zx279133/zwrt-zte-zx279133-star_sg350h-initramfs.itb
```

镜像内的 `/etc/sg350h-lab-build` 记录了对应的 ZWRT 提交号和补丁 SHA-256。

## 内存启动

自动启动需要开两个终端：

```sh
# 终端 1：TFTP 服务（绑定 69 端口需 root），向 192.168.1.1 提供一次下载
sudo ./ppu board serve-tftp IMAGE.itb --sha256 "$(shasum -a 256 IMAGE.itb | cut -d' ' -f1)" --wait 600
```

```sh
# 终端 2：运行后给开发板上电或复位，自动捕获 U-Boot、下载、校验 CRC32 并引导
./ppu board uboot-boot-fit IMAGE.itb --log /tmp/boot-uart.log [--port /dev/ttyUSB0]
```

手动在 U-Boot `=>` 提示符下启动：

```text
tftpboot 0x93000000 192.168.1.3:zwrt-zte-zx279133-star_sg350h-initramfs.itb
crc32 0x93000000 <文件长度十六进制>
setenv bootargs "earlycon console=ttyAMA0,115200n8 rootfstype=squashfs ro rootwait"
bootm 0x93000000
```

相关辅助命令与脚本：

- `ppu board catch-uboot [秒数] [串口]`：单独捕获 U-Boot 提示符。
- `ppu board uart`、`ppu board uart-monitor`：记录串口日志，后者支持 USB 串口重新枚举后自动重连。
- `sh tools/watchdog_reset.sh`：开发板已在运行实验镜像时触发复位。普通 `reboot` 在该镜像上可能卡住，脚本会令 procd 停止喂狗，约 30 秒后硬件看门狗复位。

## 连接检查

每次内存启动都会重新生成 SSH 主机密钥（root 无密码），先清理旧记录再查询板端状态：

```sh
ssh-keygen -R 192.168.1.1 -f ~/.ssh/known_hosts_zx279133_lab
./ppu lab info
```

输出应包含 `abi=2`、固件 CRC `ef1d7647` 和实验区范围 `7616-8191`。默认连接 `root@192.168.1.1`，可用 `--host`、`--user`、`--timeout` 或环境变量 `PPU_HOST`、`PPU_USER` 覆盖。同一时间只运行一个 `ppu lab` 客户端。

## 捕获报文

`examples/asm/capture.asm` 包含三条 `nop` 和一条 `trap`：

```sh
./ppu lab capture examples/asm/capture.asm --hook 561 --traffic
./ppu lab release
```

`capture` 会按需执行 `clear`、写入程序并重试 `run`（默认最多 20 次）。`--traffic` 会在主机端发送 UDP 流量触发送 CPU 路径（PC 561）。捕获成功时输出 `rc=0`、`trap_pc=7619`、129 个上下文 32 位字及 `r0`–`r63` 解码结果；加 `--json` 输出 JSON（也可保存下来供 `ppu sim --context` 使用）。实验结束执行 `release` 还原实验区。

## 持续挂接（attach）

`examples/asm/passthrough.asm` 是最小的可挂接程序（`nop` + `ret_hook`），实验区起点为 `7616`（见 `data/lab-abi2.json` 或 `ppu lab info`）：

```sh
./ppu lab load examples/asm/passthrough.asm
./ppu lab attach 561 7616 5000
ping -c 20 192.168.1.1
./ppu lab info
./ppu lab detach
./ppu lab release
```

租约 5000 ms 到期后会自动卸下。`info` 中 `attached=-1` 表示已卸下，此时再调用 `detach` 返回 `ENODATA`。

## 单步跟踪

无需加载程序，在有流量经过目标挂钩点时直接跟踪：

```sh
sudo ping -i 0.01 -c 3000 192.168.1.1 >/dev/null &
./ppu lab trace 561 64 > /tmp/t561.txt
./ppu trace-view /tmp/t561.txt --html /tmp/t561.html
./ppu sim --replay /tmp/t561.txt
```

指定 `trace HOOK N --entry ENTRY` 可以从实验区入口开始单步跟踪，用于调试自定义程序。`ppu sim --replay` 可拿板子上录下的跟踪逐条核对模拟器与硬件是否一致。

## 路由快速路径环境（PC 935）

PC 935 仅在硬件卸载生效的转发流上经过。仓库提供 VLAN 331 ↔ 332 路由测试脚本来建立该路径：

1. 将 `tools/device_vlan_lab.sh` 复制到开发板执行 `sh device_vlan_lab.sh setup`。脚本会在 `br-lan` 上建立 VLAN 331/332 子接口（`198.18.133.1/24`、`198.18.134.1/24`）、静态邻居和仅放行测试 UDP（端口 41331/41332）的防火墙规则，并输出路由器 MAC。
2. 在主机端编译并运行探针：

```sh
cc -O2 -o vlan_route_probe tools/vlan_route_probe.c -lpcap
sudo ./vlan_route_probe <网卡> <路由器MAC> [331|332 [PCP]]
```

正常输出为 `10/10 packets, TTL 63`（不传方向参数时双向各发 10 个包）。

3. 跑几轮探针让连接进入 established 后，在开发板上执行：

```sh
sh device_vlan_lab.sh offload
sh device_vlan_lab.sh show
```

`show` 中出现 conntrack 记录以及硬件流表里带 `queue` 的条目，即说明该流已进入硬件卸载。硬件卸载依赖持续的双向流量，实验时让探针循环运行；结束后执行 `sh device_vlan_lab.sh cleanup`。

## 编译并运行 ppuc 程序

在探针循环运行时，捕获第一个路由 UDP 报文（`examples/ppuc/proto_trap.c`）：

```sh
./ppu cc examples/ppuc/proto_trap.c --out-prefix /tmp/proto_trap
./ppu lab capture /tmp/proto_trap.json --hook 935 --attempts 50
./ppu lab release
```

捕获成功时对应寄存器的值为 `0x11`（IPv4 UDP 协议号 17）。

改写出口 802.1p 优先级（`examples/ppuc/pcp_mark.c`；先通过 `device_vlan_lab.sh show` 或 `capture` 核对当前流的队列号）：

```sh
./ppu cc examples/ppuc/pcp_mark.c --out-prefix /tmp/pcp_mark
./ppu lab load /tmp/pcp_mark.json
./ppu lab attach 935 7616 60000
sudo tcpdump -e -n -i <网卡> vlan
./ppu lab detach && ./ppu lab release
```

`tcpdump` 中 VLAN 331→332 方向的帧会显示 `vlan 332, p 5`，反方向保持 `p 0`。

硬件端口过滤（`examples/ppuc/port_drop.c`，丢弃 IPv4 头为 20 字节且目的端口为 41332 的报文）：

```sh
./ppu cc examples/ppuc/port_drop.c --out-prefix /tmp/port_drop
./ppu lab load /tmp/port_drop.json
./ppu lab attach 935 7616 60000
./ppu lab detach && ./ppu lab release
```

实测 VLAN 331→332 方向全部丢弃，反方向不受影响，卸下后恢复。

## 常驻用户程序部署（user slot）

调试完成后，如需不依赖调试接口、开机自动加载并持续运行用户程序，可使用常驻用户程序槽（user slot）。`kernel/ppu-user-slot.patch` 与 `kernel/ppu-lab-debugfs.patch` 二选一：开发用实验镜像，部署用 user slot 镜像。

1. 将 `.asm` 或 `.c` 源码打包为用户程序镜像（会执行完整汇编静态检查，默认禁止 `trap`）：

```sh
./ppu pack examples/asm/port_drop.asm --hook 935 -o zx279133-ppu-user.bin
```

2. 构建带 user slot 的镜像（以普通用户运行）：

```sh
SG350H_PPU_USER_BIN=/path/zx279133-ppu-user.bin bash kernel/build_ppu_user_image.sh ~/ZWRT
```

程序会被放入镜像的 `/lib/firmware/zx279133-ppu-user.bin`，开机由驱动和 `/etc/init.d/ppu-user` 自动加载。

3. 在开发板上查看状态或运行时卸下/重装（更换 `/lib/firmware/zx279133-ppu-user.bin` 时需先 `unload` 再 `load`）：

```sh
cat /sys/module/npu/parameters/ppu_user_state
echo unload > /sys/module/npu/parameters/ppu_user
echo load > /sys/module/npu/parameters/ppu_user
```

4. 救援禁用：设置内核模块参数 `ppu_user_disable=1`（构建时传入 `SG350H_PPU_USER_DISABLE=1` 会写入 `/etc/modules.d/30-zte-npu`）。

## 故障恢复

若实验过程中网络中断或 ME 未自动恢复，按以下顺序处理：

```sh
./ppu lab info          # 检查 attach 状态
./ppu lab detach        # 如仍挂接先卸下
./ppu lab recover 561   # 恢复停机的 ME（或使用 resume <PC>）
./ppu lab regs 1        # 确认停机掩码为 0
./ppu lab release
```

若仍无法恢复，运行 `sh tools/watchdog_reset.sh` 或断电重启。单报文超过约 1.2 万–1.6 万条指令的执行预算时硬件会中止该报文处理，不会拖死 ME 或影响网络。
