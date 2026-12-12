# ppuc 编译器

`ppu cc` 将精简的类 C 源码编译为 PPU 汇编，自动插入写后读保护 `nop` 并调用汇编器执行静态检查。

语言支持循环（`while`、`for`、`do ... while`、`break`、`continue`，不限制循环次数）、短路逻辑运算（`&&`、`||`、`!`）、`switch`、`const`、内联函数（`inline`，调用处展开，不允许递归）、按字段名读报文头、加减与按位与 `&`、无符号大小比较，以及 `drop();`。不支持递归、指针、堆分配、32 位算术和非内联函数调用。所有顶层执行路径必须以 `return;`（回原厂路径）、`trap();`（停机捕获）或 `drop();`（丢包）结束，变量全部放在寄存器中。

## 语法（EBNF）

```ebnf
program         = { inline_func }, hook_decl, ( block | { statement } ) ;
inline_func     = "inline", type, identifier, "(", [ param_list ], ")", block ;
param_list      = type, identifier, { ",", type, identifier } ;
hook_decl       = "hook", hook_name, ";" ;
hook_name       = "lan_ingress" | "lan_egress" | "routed_fastpath" ;
block           = "{", { statement }, "}" ;
statement       = block | var_decl | assignment | if_stmt | while_stmt
                | for_stmt | do_stmt | switch_stmt | break_stmt | continue_stmt
                | return_stmt | trap_stmt | drop_stmt | set_l2_tci_stmt ;
var_decl        = [ "const" ], type, identifier, [ "=", expression ], ";" ;
type            = "u8" | "u16" | "u32" ;
assignment      = lvalue, "=", expression, ";" ;
lvalue          = identifier | packet_load | meta_load ;
if_stmt         = "if", "(", expression, ")", statement, [ "else", statement ] ;
while_stmt      = "while", "(", expression, ")", statement ;
for_stmt        = "for", "(", [ var_decl | assignment | ";" ],
                  [ expression ], ";", [ lvalue, "=", expression ], ")", statement ;
do_stmt         = "do", statement, "while", "(", expression, ")", ";" ;
switch_stmt     = "switch", "(", expression, ")", "{", { case_clause }, "}" ;
case_clause     = ( "case", integer | "default" ), ":", { statement } ;
break_stmt      = "break", ";" ;
continue_stmt   = "continue", ";" ;
return_stmt     = "return", [ expression ], ";" ;
trap_stmt       = "trap", "(", ")", ";" ;
drop_stmt       = "drop", "(", ")", ";" ;
set_l2_tci_stmt = "set_l2_tci", "(", expression, ")", ";" ;
expression      = primary | "!", primary | expression, binop, expression ;
binop           = "||" | "&&" | "&" | "==" | "!=" | "<" | "<=" | ">" | ">="
                | "+" | "-" | "<<" ;
primary         = integer | identifier | inline_call | named_field
                | packet_load | meta_load | "(", expression, ")"
                | primary, "[", integer, ":", integer, "]" ;
inline_call     = identifier, "(", [ expression, { ",", expression } ], ")" ;
named_field     = "ip.ver_ihl" | "ip.ttl" | "ip.proto" | "udp.dport" | "tcp.dport" ;
packet_load     = "pkt", ".", layer, ".", type, "[", integer, "]" ;
layer           = "l2" | "l3" | "l4" | "hdr" ;
meta_load       = "meta", "[", integer, "]" ;
```

支持 `//` 与 `/* */` 注释；整数支持十进制和 `0x` 十六进制，可用下划线分隔。`const` 声明必须带初始值且不可重新赋值；`inline` 函数必须位于 `hook` 声明之前且每条路径必须返回对应类型的值。在 `if`/`else` 或循环体内声明变量需要花括号。

## 挂钩点与支持的操作

| 挂钩点 | PC | 说明 | 允许的报文读取与动作 |
| --- | --- | --- | --- |
| `lan_egress` | 561 | 送 CPU 报文路径入口（入口 `r6 = 0`，基址在 PC 595/642 才设置） | 无报文读取；支持 `return;`、`trap();` |
| `lan_ingress` | 10 | 入口查询点（经过流量类型尚未确定） | 无报文读取；支持 `return;`、`trap();` |
| `routed_fastpath` | 935 | 硬件卸载转发快速路径（队列与出口标签已写入，提交之前） | `pkt.l3`、命名报文头字段；支持 `set_l2_tci()`、`drop();`、`return;`、`trap();` |

命名报文头字段（仅在 `hook routed_fastpath;` 可用，为 `pkt.l3` 的语法糖）：

| 字段 | 等价读取 | 类型 | 说明 |
| --- | --- | --- | --- |
| `ip.ver_ihl` | `pkt.l3.u8[0]` | `u8` | IPv4 版本与头长（20 字节标准头为 `0x45`） |
| `ip.ttl` | `pkt.l3.u8[8]` | `u8` | IPv4 TTL（尚未在硬件上实测读取） |
| `ip.proto` | `pkt.l3.u8[9]` | `u8` | IPv4 协议号（如 UDP 为 `17`） |
| `udp.dport` / `tcp.dport` | `pkt.l3.u16[22]` | `u16` | IPv4 头为 20 字节时的 UDP/TCP 目的端口（使用前先判断 `ip.ver_ihl == 0x45`） |

读写与动作支持范围：

- 读 metadata：`meta[0x18xx]`（产出 `u32`）。
- 写 metadata：`meta[0x18xx] = expr;`，仅允许 8 字节对齐且偏移 bit 3 为 0 的 `0x1800`–`0x18f8`（已验证的 `0x1b` 形式）。
- 写报文：仅支持 `set_l2_tci(expr)`（写以太网头偏移 14 处的 16 位 TCI）。
- 丢包：`drop();`，仅在 `hook routed_fastpath;` 可用，生成 `.extern_target 4286` 与 `jmp 4286`（跳往原厂丢包例程）。
- L4 原始读取（`pkt.l4.*`）当前禁用（编码未知）。

## 代码生成与运算限制

- `==`、`!=` 及无符号 `<`、`<=`、`>`、`>=` 编译为 `cbr`（立即数上限 16 位；`<`、`<=`、`>`、`>=` 仅支持 `u8`/`u16`）。
- `&&`、`||`、`!` 采用短路求值。
- `x & (1 << n)` 编译为 `breg_branch`；移位运算符 `<<` 仅支持该单比特测试形式。
- `+`、`-` 限 `u8`/`u16`（立即数用 `add_imm`/`sub_imm`，寄存器-寄存器运算目前仅支持 `u8` 加法 `add_r`）；按位与 `&` 编译为 `and_r`；位或 `|` 未在硬件验证，暂不支持。
- `switch` 采用 C 风格 fallthrough，`break;` 跳出；`case` 值须为不大于 `65535` 的整数常量。
- `inline` 函数在调用处展开，静态检查拒绝直接或间接递归。
- 常量赋值由两条 16 位 `movi` 完成。
- 任意写寄存器指令后，若下一条指令读取该寄存器，编译器自动插入 `nop`。

## 挂钩点寄存器池

程序执行完会跳回原厂路径，因此变量只能从不会破坏后续原厂逻辑的寄存器池中分配：

| 挂钩点 | 寄存器池 | 来源 | 说明 |
| --- | --- | --- | --- |
| 561、10 | `r4`、`r5`、`r30`、`r31` | 静态分析 | 这些寄存器在任何后续读取前都会被原厂指令整字重写（未知语义指令按“读全部寄存器”保守处理，位域写入不计作重写） |
| 935 | `r28`–`r31` | 实测 | 静态分析止于 PC 936 的条件调用；在硬件快速路径上该调用未触发，PC 937 提交后 ME 释放且寄存器不跨报文。生成的汇编头部会附带一段 `WARNING` 说明该前提 |

静态池由 `ppu liveness` 生成至 `data/hook-registers.json`，实测池保存在 `data/hook-registers-empirical.json`。可用 `--unsafe-regs r20,r21` 手动指定寄存器池进行实验。

## 命令行

```sh
ppu cc [--out-prefix OUT_PREFIX] [--emit-asm] [--unsafe-regs UNSAFE_REGS] source
ppu liveness [--binary BINARY] [--out OUT] [--hw-observations HW_OBSERVATIONS]
```

- `--out-prefix OUT_PREFIX`：生成 `PREFIX.bin`、`PREFIX.json` 和 `PREFIX.lst`。
- `--emit-asm`：打印汇编；配合 `--out-prefix` 同时写出 `PREFIX.asm`。
- `--unsafe-regs`：逗号分隔的 SPR 列表（`r0`–`r31`）。
- `ppu liveness` 默认输入 `firmware/community-mcode_intel.bin`，默认输出 `hook-registers.json`；可传入 `--hw-observations data/hw-semantics.json` 结合硬件单步观察结果分析。

示例见 `examples/ppuc/` 与 [EXAMPLES.md](EXAMPLES.md)。
