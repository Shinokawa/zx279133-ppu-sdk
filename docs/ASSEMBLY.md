# 汇编语言与 ppu as / ppu dis

`ppu as`（别名 `ppu assemble`）与 `ppu dis`（别名 `ppu disassemble`）提供 PPU 文本汇编、二进制反汇编和静态检查。

## 语法与伪指令

- 注释用 `#` 或 `;`；助记符与寄存器名不区分大小写。
- 标签写作 `label:`，可单独成行或与指令同行。
- `.org PC` 设置当前 PC；`.org lab` / `.org lab+N` 相对实验区起点（取自 `data/lab-abi2.json`，当前为 `7616`）。
- `.region FIRST LAST` 覆盖默认实验区范围。
- `.extern_target PC[, PC...]` 声明允许跳往程序外的原厂地址（例如 `.extern_target 4286` 配合 `jmp 4286` 跳往原厂丢包例程）。
- `.word 0x...` 原样输出 64 位字，用于暂无机内助记符的指令。
- `nop`、`idle`、`jr`（`ret`）、`commit_eop`、`trap`、`ret_hook` 无操作数；`ret_hook` 跳转到实验区 trampoline 返回原厂路径。

## 寄存器与寻址

- `rN` 表示原始寄存器 `0`–`63`；`SPR[N]` 等价于 `r0`–`r31`，`RES[N]` 等价于 `r32+N`。
- 位域写作 `rN[msb:lsb]`，单比特写作 `rN[bit]`。
- `movi`、`clr`、`ld_meta`、`ld_pkt`、`mov`、`reg_copy`、`mov_x`、`copy`、`add_imm`、`sub_imm`、`add_r`、`xor_r`、`and_r` 的目的寄存器仅限 `r0`–`r31`。
- metadata 偏移按原始编码书写，如 `ld_meta r3, META[0x1858]`。
- `ld_pkt` 接受原始偏移（`PKT[0x2818]`），也接受 `PKT[L3+9]`、`PKT[HDR+12..15]`（L3 相对 = `0x2800 + 2×偏移`），所写宽度需与 `subop` 一致；8 字节读取写作 `ld_pkt r30:r31, ...`。

## 助记符

反汇编输出与下表语法一致，可无损往返：

| 指令族 | 写法 | 示例 |
| --- | --- | --- |
| `nop` / `idle` / `jr` / `commit_eop` / `trap` / `ret_hook` | 无操作数 | `ret_hook` |
| `jmp` | `jmp TARGET` | `jmp done` |
| `movi` | `movi rN[msb:lsb], IMM[, mode=N]` | `movi r2[7:0], 0x01` |
| `clr` | `clr rN[msb:lsb]` / `clr rN` / `clr r(N-1):rN` | `clr r4:r5` |
| `cbr` | `cbr rN[msb:lsb] OP IMM -> TARGET`（`OP` 为 `==`、`!=`、`<`、`<=`、`>`、`>=`，16 位立即数） | `cbr r16[7:0] == 0x32 -> 6006` |
| `call` | `call TARGET, cond=0x...` | `call 4378, cond=0x3180` |
| `branch_bit` | `branch_bit YES, NO, bit=N, want=0\|1` | `branch_bit l1, l2, bit=0, want=1` |
| `breg_branch` | `breg_branch YES, NO, rN[bit]` | `breg_branch v6, v4, r10[3]` |
| `add_imm` / `sub_imm` | `add_imm` / `sub_imm DST_FIELD, SRC_FIELD, IMM12` | `sub_imm r20[7:0], r20[7:0], 1` |
| `add_r` | `add_r rD[msb:lsb], rD[7:0], rS[msb:lsb]`（8 位） | `add_r r20[7:0], r20[7:0], r21[7:0]` |
| `xor_r` / `and_r` | `xor_r` / `and_r rD, rS1, rS2` | `and_r r20, r20, r21` |
| `ld_meta` | `ld_meta rN, META[OFFSET][, extra=0x...]` | `ld_meta r3, META[0x1858]` |
| `ld_pkt` | `ld_pkt rN, PKT[OFFSET][, subop=0x...][, width=N][, offset_mode=...]` | `ld_pkt r28, PKT[0x282c], subop=0x521` |
| `ld_key` | `ld_key KEY[N], PKT[OFFSET], low16=0x...` | |
| `mov` | `mov rD, rS` | `mov r0, r32` |
| `reg_copy` | `reg_copy D, S, mode=N, subop=0x...` | `reg_copy r10[0], r4[16], mode=0, subop=0x520` |
| `mov_x` / `copy` | `mov_x` / `copy DST_FIELD, SRC_FIELD[, mode=0\|8]` | `mov_x r20[7:0], r21[15:8], mode=8` |
| `key_copy` | `key_copy KEY[0..N] <- rN[msb:lsb]`（`N = 1..3`） | `key_copy KEY[0..1] <- r4[15:0]` |
| `zcam_lookup` | `zcam_lookup SDT`（`0`–`511`） | `zcam_lookup 36` |
| `st_meta` | `st_meta META[0x18xx] <- rN` / `rN[msb:lsb]`（16 位） | `st_meta META[0x1868] <- r4` |
| `st_pkt16` | `st_pkt16 L2+14 <- rN` | `st_pkt16 L2+14 <- r30` |
| 其他 | `.word 0x...` | `.word 0x0505202a00000527` |

## 静态检查

默认全部开启，出错即中止汇编：

1. 每个输出字小于 `2^59`。
2. `jmp` 的 `所在PC+1` 字段自动计算，无需在源码中填写。
3. `cbr` 目标必须小于 `8192`。
4. 跳转目标必须位于程序内、`.region` 内或由 `.extern_target` 声明（`ret_hook` 例外）。
5. 程序末尾必须是终止指令（`jmp`、`ret_hook`、`trap`、`jr`）。默认允许向后跳转（循环）；如需限制为仅向前跳转，传入 `--forward-only`（`--allow-backward` 显式允许，与默认行为一致）。
6. 写后读（RAW）冒险检查：写寄存器指令之后紧跟的指令不得读取该寄存器。
7. 存储保护检查：连续存储指令之后必须有 `nop`（`--strict-store-guard` 要求每条存储后均紧跟 `nop`）。

`--no-hazard-check` 关闭第 6、7 项；`--no-control-flow-check` 仅用于反汇编语料往返测试。

## 命令行

```sh
ppu as [--origin ORIGIN] [--abi ABI] \
    [--no-hazard-check] [--strict-store-guard] [--forward-only] \
    [--allow-backward] [--no-control-flow-check] \
    [--out-prefix OUT_PREFIX] [--format {listing,json,bin}] source

ppu dis [--container] [--explain] [--origin ORIGIN] \
    [--start START] [--count COUNT] [--abi ABI] \
    [--out-prefix OUT_PREFIX] [--format {asm,listing,json,bin}] binary
```

输出格式包括 `listing`（PC、指令字与源码清单）、`json`（`{pc: word}`，可直接给 `ppu lab load` 或 `ppu sim` 使用）、`bin`（每字 8 字节大端）以及反汇编专用的 `asm`。

### 反汇编参考解读（`--explain`）

`ppu dis ... --format asm --explain`（仅在 `--format asm` 时可用）会在汇编器尚写不出助记符的行（`.word`）、部分支持的指令以及 `call` 行末尾追加 `ref: ...` 注释，给出指令解读，例如：

```asm
.word 0x0018000360000003 ; raw_op00 (encoding-only) | ref: lkup.stat s0, #27
call 4378, cond=0x3180 ; ref: [r11.12] call 4378
```

上例 `call` 注释表示条件读取 `r11` 的第 12 位。

解读按 [cnjn/zx279133_npu](https://github.com/cnjn/zx279133_npu) 公开的指令格式实现（条件执行前缀、16 种比较、查表引擎、逻辑/移位、按字节搬运等）。这些格式未在本项目板子上验证，只用于阅读反汇编，汇编器和 `ppuc` 不会生成这些写法。在社区微码的原厂主程序（PC `0`–`5271`）中，共有 1438 条只能写成 `.word` 的指令，其中 1335 条有参考解读，完全没有解读的剩余 103 条（约 2%）。

示例见 `examples/asm/`；上游 `zfp-esp`（原 D-10）、`zfp-acl`、`zfp-sqm` 等程序的逐位重建夹具位于 `tests/fixtures/upstream/`。
