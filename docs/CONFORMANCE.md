# 指令集一致性测试与质量检查

`ppu conformance` 在真实开发板上自动检验指令编码、寄存器映射和语义假设是否成立，适用于更换开发板、微码版本或同系列芯片（如 ZX279132）时做兼容性核对。测试用例定义保存在 `data/conformance-cases.json`。

## 硬件一致性测试运行方式

确保开发板已启动实验镜像且 `./ppu lab info` 正常，同时主机持续向目标挂钩点发送流量（PC `935` 需要持续的硬件卸载路由流；测试 PC `561` 时可运行 `sudo ping -i 0.01 192.168.1.1`），然后执行：

```sh
./ppu conformance --dry-run                  # 不连板：仅打印每个测试对应的汇编程序
./ppu conformance --output report.json       # 连板运行全部测试并保存 JSON 报告
./ppu conformance --hook 561 --chip "我的板子说明" --output report.json
```

套件只使用 `clear`/`load` 和 `run`/`trace`，不使用 `attach`。每次执行后都会检查停机掩码，必要时自动 `resume HOOK`，并回读挂钩点原指令确认恢复。

## 测试列表（`data/conformance-cases.json`，共 17 组）

| 测试 | 检查内容 |
| --- | --- |
| `context_map_spr_markers` | 用 `movi` 向 `r0`–`r31` 写标记值，核对上下文第 `64+N` 字的高低 16 位 |
| `context_map_res_mov` | 对 `r32`–`r63` 执行 `mov r0, rN`，核对 `r0` 等于上下文第 `64+N` 字 |
| `cbr_truth_tables` | `cbr` 真值表：bit 10 为不等比较，立即数 = `(imm_hi << 5) \| imm5` |
| `movi_field_writes` | `movi` 仅修改目标位域（字节、非对齐、整字、单比特），其余位不变 |
| `ld_meta_sanity` | `ld_meta` 正常完成、不提前停机、不破坏无关寄存器 |
| `ld_pkt_sanity` | 4 字节 `ld_pkt` 读取值等于上下文报文内存对应位置的大端 4 字节 |
| `trap_resume` | 单条 `trap` 程序在入口捕获后，挂钩点、ME 和停机掩码均正常恢复 |
| `trace_consistency` | 单步跟踪固定程序：上下文连续可重建、走预期 `cbr` 分支、停在 `trap` 前 |
| `alu_imm_truth` | `add_imm` / `sub_imm` 位域加减与无符号回绕 |
| `alu_reg_truth` | `add_r`、`xor_r`、`and_r` 寄存器运算 |
| `cbr_extended_truth` | `cbr` 无符号大小比较（`<`、`<=`、`>`、`>=`）真值表 |
| `movi_clear` | `clr` 位域清零与连续寄存器对清零 |
| `st_meta_lanes` | `st_meta` 32 位整字写入与 16 位半字写入 |
| `mov_x_copy` | `mov_x` / `copy` 位域插入与提取 |
| `key_copy` | `key_copy` 2/3/4 字节写入 key 缓冲 |
| `zcam_lookup` | `zcam_lookup` 响应寄存器写入 |
| `commit_eop` | 报文提交与 ME 释放 |

## 参数

```sh
ppu conformance [--host HOST] [--user USER] [--debugfs DEBUGFS] \
    [--timeout TIMEOUT] [--chip CHIP] [--hook HOOK] [--nsteps NSTEPS] \
    [--max-trace-us MAX_TRACE_US] [--packet-base PACKET_BASE] \
    [--packet-context-byte PACKET_CONTEXT_BYTE] [--abi-path ABI_PATH] \
    [--region FIRST LAST] [--output OUTPUT] [--dry-run]
```

- `--hook`：挂钩点，默认 `935`（在送 CPU 流量下测试时可传入 `561`）。
- `--max-trace-us`：`trace_consistency` 的单步跟踪耗时上限（默认 `50000` 微秒）。
- `--nsteps`（默认 `8`）、`--packet-base`（默认 `0x2800`）、`--packet-context-byte`（默认 `146`）、`--region`（默认 `7616 8183`）：C 版直接运行 `data/conformance-cases.json` 中的预生成用例，不支持自定义这些参数。

## 结果判断

报告中记录了芯片说明、时间戳、每组测试结论和每项检查的期望/实测值。若出现失败，先检查微码 CRC 是否为 `0xef1d7647` 或芯片差异；其中 `cbr_truth_tables` 失败会影响所有条件跳转指令的生成。

## 离线测试与 CI 检查

运行 `make test` 不接触硬件，包含：

- 单元测试（`tests/test_core`）
- 49 个 `ppuc` 编译用例（`tests/diff/ppuc_cases`）
- 118 个 SDK 协议与操作用例（`tests/diff/sdk_cases`）
- 一致性测试程序的模拟器校验（`tests/conformance_sim`）
- 19 个程序测试（`ppu test tests/programs/*.test`）
- 标准答案比对（`tests/golden/check.sh`；通过 `sh tools/fetch_firmware.sh` 下载社区微码后，同时验证整份社区微码反汇编再汇编逐位一致以及活跃性分析输出）

CI（`.github/workflows/ci.yml`）覆盖：

- `gcc` 与 `clang` 编译和 `make test`
- AddressSanitizer、UndefinedBehaviorSanitizer 与内存泄漏检查
- 代码格式检查（`make check-format`，Linux 内核风格，每行不超过 100 列）
- 5 个模糊测试目标（`make fuzz`：`asm`、`ppuc`、`json`、`pack`、`trace`，CI 中各跑 30 秒）
- `kernel/*.sh`、`tools/*.sh` 脚本语法检查与 `tools/vlan_route_probe.c` 编译检查
