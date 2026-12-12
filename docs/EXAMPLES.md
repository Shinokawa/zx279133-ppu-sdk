# 示例与测试夹具

示例程序位于 `examples/`，`make test` 会通过标准答案比对与 `ppu test` 离线验证全部示例的汇编、编译与模拟执行。上板与常驻部署步骤见 [TUTORIAL.md](TUTORIAL.md)。

## 汇编示例（`examples/asm/`）

### `capture.asm`

```asm
.org lab
nop
nop
nop
trap
```

运行 `./ppu lab capture examples/asm/capture.asm --hook 561 --traffic`。首个经过挂钩点的报文会在 `trap`（PC `7619`）处停机，返回 129 个上下文字（报文内存、`r0`–`r63`、标志字）后恢复运行。适合用来查看目标挂钩点的寄存器和报文内存状态。

### `passthrough.asm`

```asm
.org lab
nop
ret_hook
```

`load` 后 `attach 561 7616 5000`。程序不做修改，经 `ret_hook` 回到实验区 trampoline 执行原指令并返回原厂路径，用于验证挂接本身不影响转发。

### `pcp_mark.asm`

```asm
.org lab
    ld_meta r30, META[0x1810]
    ld_meta r31, META[0x1868]
    nop
    cbr     r30[15:7] == 4 -> chk_vlan
    ret_hook
chk_vlan:
    cbr     r31[27:16] == 0x14b -> mark
    ret_hook
mark:
    movi    r30[15:0], 0xa14c
    nop
    st_pkt16 L2+14 <- r30
    nop
    ret_hook
```

挂接在 PC `935`（硬件卸载转发快速路径）。当队列号等于 `4` 且入口 VLAN 为 `331` 时，将出口标签改写为 PCP `5`、VID `332`。在 VLAN 331 ↔ 332 环境下实测：331→332 方向出口帧变为 `vlan 332, p 5`，反方向不变，单次挂接改写约 1300 帧，探针全程 `10/10` 无丢包。

队列号 `4` 取决于当前环境，使用前可先用 `device_vlan_lab.sh show` 或 `capture` 确认流表队列号。`r30`/`r31` 来自 PC 935 的寄存器池（`r28`–`r31`）。

### `port_drop.asm`

```asm
.org lab
.extern_target 4286
    ld_pkt  r28, PKT[0x282c], subop=0x521
    nop
    cbr     r28[15:0] == 0xa174 -> drop
    ret_hook
drop:
    jmp     4286
```

挂接在 PC `935`，读取 L3+22 处的 16 位目的端口（IPv4 头 20 字节时对应 UDP/TCP 目的端口），命中 `0xa174`（41332）时跳往原厂丢包例程 PC `4286`。在 VLAN 331 ↔ 332 环境下实测：331→332 方向全部丢弃，反方向不受影响，卸下后恢复；亦可通过 `./ppu pack examples/asm/port_drop.asm --hook 935 -o zx279133-ppu-user.bin` 打包为开机常驻程序。

### `loop.asm`

```asm
.org 7616
movi r20[15:0], 3
movi r20[31:16], 0
nop
loop:
sub_imm r20[7:0], r20[7:0], 1
nop
cbr r20[7:0] != 0 -> loop
ret_hook
```

演示 `sub_imm` 与默认允许的向后跳转循环（见 `tests/programs/asm_loop.test`）。

## ppuc 示例（`examples/ppuc/`）

### `pcp_mark.c`

```c
hook routed_fastpath;

u32 qid = meta[0x1810];
u32 vlan = meta[0x1868];
if (qid[15:7] == 4) {
    if (vlan[27:16] == 0x14b) {
        qid = 0xa14c;
        set_l2_tci(qid);
    }
}
return;
```

`pcp_mark.asm` 的类 C 版本，编译结果与手写汇编等价，在 SG350H 上实测效果相同。

### `port_drop.c`

```c
hook routed_fastpath;

if (pkt.l3.u8[0] == 0x45) {
    u16 dport = pkt.l3.u16[22];
    if (dport == 41332) {
        drop();
    } else {
        return;
    }
} else {
    return;
}
```

先判断 IPv4 头为 20 字节（`pkt.l3.u8[0] == 0x45`），再读取目的端口并调用 `drop();`。在 SG350H 上实测结果与 `port_drop.asm` 一致。

### `proto_trap.c`

```c
hook routed_fastpath;

u8 proto = pkt.l3.u8[9];
if (proto == 17) {
    trap();
} else {
    return;
}
```

读取 IPv4 头部协议字段（生成 `ld_pkt r28, PKT[0x2812], subop=0x520`），捕获首个路由 UDP 报文。在 VLAN 路由环境下 `capture` 三次均停在 `trap`，`r28 = 0x11`。

### `ipv6_split.c`

```c
hook routed_fastpath;

u8 next_header = pkt.l3.u8[6];
u8 hop_limit = pkt.l3.u8[7];
if (next_header == 58) {
    if (hop_limit & (1 << 0)) {
        trap();
    } else {
        return;
    }
} else {
    if (next_header == 17) {
        return;
    } else {
        return;
    }
}
```

演示 IPv6 `next header` / `hop limit` 读取、嵌套 `if`/`else` 和单比特测试。因测试环境无 IPv6 路由流量，该示例只做过编译与模拟器检查，未上板运行。

### 其他语言特性示例

以下示例均配有 `tests/programs/` 下的离线模拟器测试：

- `loops.c`：演示 `for`、`while`、`do ... while`、`continue`、`const` 与 `&&`（`ppuc` 循环已在 PC 935 硬件上实测 100–3000 次迭代计数正确）。
- `switch.c`：演示 `switch` / `case` / `default`（C 风格 fallthrough）以及 `trap()` / `return` / `drop()`。
- `inline.c`：演示 `inline` 函数定义与调用展开。
- `short_circuit.c`：演示 `&&`、`||` 短路求值（左侧已决断时不执行右侧内联函数调用）。
- `named_fields.c`：演示命名报文头字段 `ip.ver_ihl`、`ip.proto`、`ip.ttl`、`udp.dport`（其中 `ip.ttl` 尚未在硬件上实测读取）。
- `alu_compare.c`：演示 `u8` 加减（`+`、`-`）与无符号大小比较（`<`）。
- 编译报错示例：`qos_mark.c`（不支持的报文写入）、`const_error.c`（对 `const` 变量重新赋值）、`recursion_error.c`（递归内联函数）。

## 测试夹具与程序测试（`tests/`）

- `tests/fixtures/upstream/zfp/`：`zfp-esp.asm`、`zfp-acl.asm`、`zfp-sqm.asm` 与 `zfp-programs.json`，对应 ZWRT 改名后的上游 `zfp-*` 运行时程序逐位重建。
- `tests/fixtures/upstream/d10_esp_rss.asm`、`d10_esp_rss_hw.asm`：上游 `zfp-esp`（原 D-10）的逐位重建夹具，`_hw` 版本按硬件 `cbr` 语义书写。
- `tests/fixtures/traces/trace-561-64.txt`、`trace-561-200.txt`：PC 561 真实单步跟踪样本，供 `ppu trace-view`、`ppu sim --replay` 和单测使用。
- `tests/programs/*.test`：19 个程序测试用例，供 `ppu test` 离线验证程序行为和编译器报错。

## 编写自定义程序的步骤建议

1. 先用 `ppu sim` 或编写 `.test` 文件通过 `ppu test` 在主机上离线验证逻辑。
2. 上板后先用 `ppu lab capture` 在目标挂钩点抓取报文，核实寄存器和报文内存的实际值（导出的 JSON 可配合 `ppu sim --context` 做离线回归）。
3. 先只读匹配并触发 `trap`，确认命中后再改成 `ret_hook` 做短租约 `attach`，最后再加入写操作或 `drop()`；确认稳定后如需开机常驻，用 `ppu pack` 打包部署到 user slot。
4. 写 metadata 前查阅 `data/metadata-map.json` 中的 `write_risk`。
