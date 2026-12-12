# 内核接口、常驻用户程序与命令行工具

## 调试接口补丁（debugfs）

`kernel/ppu-lab-debugfs.patch` 在 ZWRT 的 ZX279133 驱动上增加 `/sys/kernel/debug/zx279133-ppu-lab`（`root`，`0600`，ABI 版本 2）。该补丁用于开发调试，与常驻用户程序补丁 `kernel/ppu-user-slot.patch` 二选一，不能同时合入。

向文件写入一条命令，再读取返回结果；每次写入会覆盖结果缓冲。出错时写入返回 `-errno`，结果缓冲为详细输出（`run`、`attach`、`detach`、`trace`）或 `error op=<命令> rc=<errno>`，首个词始终为命令名。

写操作要求运行社区微码（CRC32 `0xef1d7647`），仅修改 PPU 指令 RAM，不写 NAND。

### 实验区与挂钩点

实验区位于 PC `7616`–`8191`（576 槽），在上游 Golden Reserve（`5748`–`8191`）顶端且全部小于 `8192`（`cbr` 可达）。内核补丁用编译期断言约束该区间落在上游保留区内。

- `7616`–`8183`：程序区（568 槽）
- `8184`–`8187`：trampoline（平时为 `trap`；挂钩时写入“被替换原指令 + 跳回挂钩点+1”）
- `8188`–`8191`：保护块（4 条 `trap`）

开机时上游驱动把保留区填满 `IDLE`。执行 `clear` 后实验区填入 `trap` 并启用影子副本（之后才允许 `wblock`、`run`、`attach`）；执行 `release` 还原为 `IDLE` 并使影子副本失效。

挂钩点清单（每次操作前均核对原指令，不符返回 `ESTALE`）：

- 支持 `attach`：`10`、`561`（原指令为 `LD_META`）、`935`（原指令为 `ST_META`）
- 仅支持 `run`/`trace`：`77`、`78`、`106`、`107`、`133`–`138`、`140`–`143`、`150`、`151`、`653`、`661`、`1277`、`1482`、`1489`、`1788`、`2949`、`2957`、`3398`、`3406`

### 命令表

| 命令 | 说明 |
| --- | --- |
| `info` | 固件 CRC/版本、ABI、实验区布局、挂钩表、attach 状态与计数 |
| `dump PC COUNT` | 只读读取任意 PC（`0`–`12287`）的指令，`COUNT <= 256` |
| `regs N` | 采样 `N`（`<= 32`）次 ME 控制寄存器 |
| `peek OFF COUNT` | 只读读取 PPS 寄存器 `0x90000`–`0x9011f` |
| `clear` | 实验区填 `trap` 并启用影子副本 |
| `release` | 实验区还原为 `IDLE` 并使影子副本失效 |
| `wblock PC W0 W1 W2 W3` | 写一个 4 字块到程序区并回读校验，每个字须小于 `2^59` |
| `context ME` | 读取指定 ME 的实时上下文（非一致快照） |
| `run HOOK ENTRY` | 临时改挂钩点跳往 `ENTRY`，等待任意 ME 停在实验区 `trap`（最长 100 ms），捕获上下文与 key 内存后恢复挂钩点并放行 ME |
| `trace HOOK N [ENTRY]` | 在 `HOOK` 下断点，取首个停下的 ME 单步执行 `N`（`<= 256`）条指令并输出每步变化，结束后放行 ME；`ENTRY` 非 0 时第一步跳进实验区 |
| `attach HOOK ENTRY LEASE_MS` | 持续挂接，程序通过 `ret_hook` 返回原厂路径；租约上限 `600000` ms |
| `renew LEASE_MS` | 续租 |
| `detach` | 恢复挂钩点、停机 ME 与 trampoline |
| `resume PC` | 手动向所有停住的 ME 注入跳往 `PC` 的指令 |

### `run` 与 `trace` 输出格式

`run` 输出：

```text
run rc=R hook=H entry=E me=M trap_pc=P stage=S stopped=xx->yy final=zz restored=0|1 resume=0|1 mask=0|1 resumed=xx swept=0 sweep_rc=0
```

捕获成功时后续附带 `words <129 个字>` 和 `key rc=R bank=B <17 个字>`；`me=255` 表示超时未捕获。

`trace` 输出：

- 首行：`trace hook=H entry=E me=M dbg=0 ctx <129 个字>`
- 每步：`s=i pc=P w=<16 位十六进制> next=N c<下标>=<新值> ...`（仅列本步变化的上下文字）
- 尾行：`end rc=R me=M steps=N stop=steps|trap|running|no-step|read resumed=xx final=xx us=<微秒>`（`stop=running` 表示 ME 执行了提交等指令正常离开调试器）

### 看门狗与恢复机制

- `attach` 租约到期后自动卸下；期间看门狗每 2 ms 检查一次，发现 ME 停机立即卸下并恢复。
- ME 停机超过约 50–70 ms 后单次注入可能不够，恢复逻辑会重复注入直至连续 4 次检查均无停机 ME（最长 60 ms）。
- `attach` 期间清零 `0x90008` 低 8 位（中断掩码），卸下时还原。
- 单报文超过约 1.2 万–1.6 万条指令的执行预算时硬件会自动中止该报文处理，ME 不会停住，网络保持正常。

### 实验镜像构建与复位

`bash kernel/build_ppu_lab_image.sh ZWRT_CHECKOUT [PATCH]` 默认校验 ZWRT `next` 提交 `5f586cd46c0ac3700f3b857de7b8a462a0e2f7c6`（可用 `SG350H_ZWRT_REF` 覆盖），结合 `kernel/lab.config` 产出 `zwrt-zte-zx279133-star_sg350h-initramfs.itb`。在 U-Boot 中用 `tftpboot 0x93000000`、`crc32`、`bootm 0x93000000` 引导。实验镜像上普通 `reboot` 可能卡住，可用 `sh tools/watchdog_reset.sh` 令 procd 停止喂狗，约 30 秒后由硬件看门狗复位。

## 常驻用户程序（user slot）

`kernel/ppu-user-slot.patch` 为部署镜像提供常驻用户程序槽，不依赖调试接口，开机自动加载一个用户程序并持续运行。该补丁与 `kernel/ppu-lab-debugfs.patch` 二选一。

### 打包（`ppu pack`）

```sh
ppu pack SOURCE --hook HOOK -o OUTPUT [--entry PC] [--crc CRC] [--allow-trap] [--json]
```

- `SOURCE` 接受 `.asm` 或 `.c` 源码（不接受 `.json`），打包前会执行完整的汇编/编译与静态检查。
- `--hook` 限 `10`、`561`、`935`；`--crc` 默认 `0xef1d7647`；默认禁止程序内出现 `trap`。
- 生成的二进制文件包含魔数（`ZXPPUUS1`）、版本、期望微码 CRC、挂钩点、入口与起止 PC、大端 64 位指令字以及尾部 CRC32 校验和。

### 构建与运行时控制

构建带 user slot 的镜像（同样默认校验 ZWRT `next` 提交 `5f586cd46c0ac3700f3b857de7b8a462a0e2f7c6`）：

```sh
SG350H_PPU_USER_BIN=/path/zx279133-ppu-user.bin \
    bash kernel/build_ppu_user_image.sh /path/to/ZWRT
```

- 程序文件位于镜像内的 `/lib/firmware/zx279133-ppu-user.bin`，开机由驱动和 `kernel/ppu-user.init`（`/etc/init.d/ppu-user`）加载。
- 卸下与加载：`echo unload > /sys/module/npu/parameters/ppu_user`、`echo load > /sys/module/npu/parameters/ppu_user`。更换程序前需先 `unload` 再 `load`。
- 状态查看：`cat /sys/module/npu/parameters/ppu_user_state`，输出 `none`、`active`、`disabled` 或 `failed:<原因>`。
- 救援禁用：内核模块参数 `ppu_user_disable=1`；构建时设置 `SG350H_PPU_USER_DISABLE=1` 会写入 `/etc/modules.d/30-zte-npu`。
- 校验与保护：微码 CRC、挂钩点或校验和不匹配时拒绝加载，不影响网络；若检测到有 ME 停在用户程序中，内核会自动卸下程序（该保护尚未在硬件上实际触发测试）。

实测状态：在 PC `935` 上验证了开机自动生效、连续 10 分钟带流量稳定运行、`unload`/`load`、禁用参数与坏文件拒绝；目前仅在 PC `935` 上测试过。

## 板端命令行（`ppu lab`）

通过 SSH 调用板端 debugfs 接口，每批命令复用单个 SSH 进程，默认目标 `root@192.168.1.1`，使用 `~/.ssh/known_hosts_zx279133_lab`：

```sh
ppu lab [--host HOST] [--user USER] [--debugfs DEBUGFS] \
    [--timeout TIMEOUT] [--ssh SSH] [--ssh-option SSH_OPTION] [--json] \
    <info|dump|regs|peek|clear|release|load|run|trace|capture|attach|renew|detach|context|resume|recover> ...
```

- `--host` 默认读取环境变量 `PPU_HOST`（未设时为 `192.168.1.1`），`--user` 默认读取 `PPU_USER`（未设时为 `root`）。
- `--json` 输出机器可读 JSON；人类可读输出按 `data/context-map.json` 解码寄存器名。
- `capture` 支持 `--hook N`、`--entry PC`、`--attempts N` 与 `--traffic`（主机端发送带标记的 UDP 测试流量）。
- `trace` 用法：`ppu lab trace HOOK N [--entry PC]`。

## 串口与启动工具（`ppu board`）

```sh
ppu board serve-tftp FILE --sha256 HEX [--host IP] [--client IP] [--wait SECONDS]
ppu board uboot-boot-fit IMAGE --log FILE [--port DEV] [--server IP] \
    [--load-address ADDR] [--bootargs ARGS] [--timeout SECONDS]
ppu board catch-uboot [SECONDS] [PORT]
ppu board uart --port DEV --log FILE --expect TEXT [--command LINE] [--timeout SECONDS] [--stop-autoboot]
ppu board uart-monitor --log FILE [--pattern GLOB] [--expect TEXT] [--timeout SECONDS] [--spam-space]
```

## 模拟器与程序测试（`ppu sim`、`ppu test`）

### 指令模拟器（`ppu sim`）

```sh
ppu sim PROGRAM [--context FILE | --packet HEX] [--trace FILE] \
    [--hook N] [--origin N] [--max-steps N] [--json]
ppu sim --replay TRACE [--replay TRACE ...] [--json]
```

- 在主机上逐条执行 `.asm`、`.c`/`.ppuc`、`.json` 或 `.bin` 程序，仅使用硬件验证过的指令语义；遇到未验证的指令会停下并说明原因。
- 输出动作（`ret_hook`、`drop`、`trap`、`commit` 或错误原因）、步数、最终寄存器、报文与 metadata；`--trace` 写出与 `ppu trace-view` 相同格式的逐步记录。
- `--replay` 接受板子上录下的单步跟踪文件，逐条核对模拟器的下一条 PC 与上下文变化是否与硬件一致。模拟器已用板端跟踪和一致性测试程序校验过。

### 程序测试（`ppu test`）

```sh
ppu test FILE...
```

运行纯文本程序测试用例（示例见 `tests/programs/`）。测试文件支持以下指令：

- `.program PATH`：被测程序（`.asm` 或 `.c`）
- `.pool r20,r21,...`：可选，`ppuc` 寄存器池覆盖
- `.hook N`：可选，模拟挂钩点
- `.context FILE` / `.packet HEX`：初始上下文 JSON 或十六进制报文（二选一）
- `.metadata OFFSET VALUE`、`.register rN VALUE`：设置初始 metadata 或寄存器值
- `.expect ...`：断言结果，支持 `action=<动作>`、`steps=<步数>`、`rN=<值>`、`packet[i]=<字节>`、`metadata[off]=<字>` 或编译错误断言 `error=<子串>`

## 单步跟踪查看器（`ppu trace-view`）

离线将原始 `trace` 输出或 JSONL 日志渲染为带反汇编、寄存器名、报文字节变化与跳转箭头的清单，支持 `.gz` 和标准输入 `-`：

```sh
ppu trace-view [--format {auto,raw,jsonl}] [--context-map CONTEXT_MAP] \
    [--html PATH] inputs [inputs ...]
```

## 数据目录与 OpenWrt 打包

- `ppu` 运行时按顺序在环境变量 `PPU_DATA`、可执行文件所在目录及上级目录的 `data/` 或 `share/ppu/`、当前目录的 `data/` 下查找 JSON 数据文件。
- `openwrt/ppu-tools/Makefile` 可将 `ppu` 与 `data/*.json` 打包进 ZWRT（安装至 `/usr/bin/ppu` 和 `/usr/share/ppu/`），直接在路由器上运行。
