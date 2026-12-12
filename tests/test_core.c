// SPDX-License-Identifier: MIT
// Offline unit tests for the PPU C libraries.

#include "assembler.h"
#include "compiler.h"
#include "liveness.h"
#include "pack.h"
#include "sdk.h"
#include "isa.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned int failures;

#define CHECK(condition)                                                                           \
	do {                                                                                       \
		if (!(condition)) {                                                                \
			fprintf(stderr, "%s:%d: check failed: %s\n", __func__, __LINE__,           \
				#condition);                                                       \
			failures++;                                                                \
		}                                                                                  \
	} while (0)

static void test_json(void)
{
	char error[256] = {0};
	PpuJson *value =
		ppu_json_parse("{\"b\":[1,true,null],\"a\":\"x\\n\"}", error, sizeof(error));
	CHECK(value != NULL);
	CHECK(ppu_json_obj_get(value, "b")->count == 3);
	CHECK(!strcmp(ppu_json_string(ppu_json_obj_get(value, "a"), ""), "x\n"));
	ppu_json_sort(value);
	char *text = ppu_json_compact(value);
	CHECK(!strcmp(text, "{\"a\":\"x\\n\",\"b\":[1,true,null]}"));
	free(text);
	ppu_json_free(value);
}

static void test_isa(void)
{
	PpuDecoded decoded = ppu_isa_decode(PPU_TRAP_WORD);
	CHECK(!strcmp(decoded.family, "raw_op00"));
	char *text = ppu_isa_format_instruction(&decoded, NULL, NULL);
	CHECK(!strcmp(text, "trap"));
	free(text);

	decoded = ppu_isa_decode(UINT64_C(0x029002100004a027));
	CHECK(!strcmp(decoded.family, "cbr"));
	CHECK(decoded.fields.target_pc == 101);
	CHECK(decoded.fields.imm16 == 1);
	text = ppu_isa_format_instruction(&decoded, NULL, NULL);
	CHECK(!strcmp(text, "cbr r2[7:0] == 0x1 -> 101"));
	free(text);

	uint64_t address = 0;
	uint64_t reg = 0;
	CHECK(ppu_isa_decode_st_meta(UINT64_C(0x040000200000011b), &address, &reg));
	CHECK(address == 0x1810);
	CHECK(reg == 4);
	CHECK(ppu_isa_decode_st_pkt16(UINT64_C(0x040000f0000001c9), &reg));
	CHECK(reg == 30);
}

/* Reference explanations, cross-checked against upstream driver annotations. */
static void test_explain(void)
{
	char text[256];

	CHECK(ppu_isa_explain(UINT64_C(0x0018000360000003), 0, text, sizeof(text)));
	CHECK(!strcmp(text, "lkup.stat s0, #27"));
	CHECK(ppu_isa_explain(UINT64_C(0x0548001800000523), 0, text, sizeof(text)));
	CHECK(!strcmp(text, "xmov idx[128..131], r3"));
	/* upstream: "b.lt r20[23:16], 52 -> 4286 (headroom drop)" */
	CHECK(ppu_isa_explain(UINT64_C(0x029884a4000fda87), 0, text, sizeof(text)));
	CHECK(!strcmp(text, "b.lt r20[23:16], 0x34, 4286"));
	/* upstream: "SPR[6][23:16] = SPR[18][15:8] + SPR[20][23:16]" */
	CHECK(ppu_isa_explain(UINT64_C(0x0601a092148000e7), 0, text, sizeof(text)));
	CHECK(!strcmp(text, "add r6[23:16], r18[15:8], r20[23:16]"));
	CHECK(!ppu_isa_explain(UINT64_C(0x068140281f400007), 0, text, sizeof(text)));
}

static void test_assembler(void)
{
	const char *source = ".org 100\n.extern_target 200\nld_pkt r3, PKT[0x2800]\nnop\n"
			     "cbr r3[7:0] == 1 -> 200\n";
	PpuAssembly assembly;
	char error[PPU_ERROR_SIZE] = {0};
	CHECK(ppu_asm_assemble(source, 100, NULL, true, false, false, true, &assembly, error,
			       sizeof(error)));
	CHECK(assembly.count == 3);
	CHECK(assembly.items[0].word == UINT64_C(0x0700c00028000520));
	CHECK(assembly.items[2].family != NULL);
	char *listing = ppu_asm_format_listing(&assembly);
	CHECK(strstr(listing, "100: 0700c00028000520") != NULL);
	free(listing);
	char *json = ppu_asm_format_json(&assembly);
	CHECK(strstr(json, "\"102\"") != NULL);
	free(json);
	ppu_asm_free(&assembly);

	uint64_t words[] = {UINT64_C(0x0704000028120520), 0, UINT64_C(0x0290ba800006c647)};
	char *disassembly = ppu_asm_disassemble_words(words, 3, 11856, NULL, error, sizeof(error));
	if (!disassembly)
		fprintf(stderr, "disassembly error: %s\n", error);
	CHECK(disassembly != NULL);
	CHECK(strstr(disassembly, "ld_pkt r16, PKT[0x2812]") != NULL);
	CHECK(strstr(disassembly, "cbr r16[7:0] != 0x12") != NULL);
	CHECK(ppu_asm_assemble(disassembly, 11856, NULL, false, false, false, false, &assembly,
			       error, sizeof(error)));
	CHECK(assembly.count == 3);
	CHECK(assembly.items[0].word == words[0]);
	CHECK(assembly.items[2].word == words[2]);
	ppu_asm_free(&assembly);
	free(disassembly);

	/* Regression: an empty st_pkt16 destination used to crash the encoder. */
	CHECK(!ppu_asm_assemble(".org lab\n    st_pkt16 <- r30\nret_hook\n", 7616, NULL, true,
				false, false, true, &assembly, error, sizeof(error)));
	CHECK(strstr(error, "st_pkt16 only supports") != NULL);
}

static void test_compiler(void)
{
	const char *source = "hook routed_fastpath;\n"
			     "u8 proto = pkt.l3.u8[9];\n"
			     "if (proto == 17) trap(); else return;\n";
	PpuCompileResult result;
	char error[PPU_ERROR_SIZE] = {0};
	CHECK(ppu_cc_compile(source, "unit.c", NULL, "r20", &result, error, sizeof(error)));
	CHECK(result.assembly.count == 6);
	CHECK(result.register_count == 1);
	CHECK(result.registers[0] == 20);
	CHECK(strstr(result.asm_text, "ld_pkt r20, PKT[0x2812]") != NULL);
	CHECK(strstr(result.asm_text, "cbr r20[7:0] == 0x11") != NULL);
	ppu_cc_result_free(&result);
}

static void test_liveness(void)
{
	uint64_t words[] = {0, UINT64_C(0x0701400018280523), UINT64_C(0x0548001800000523),
			    PPU_RET_WORD};
	char error[PPU_ERROR_SIZE] = {0};
	PpuJson *report = ppu_liveness_analyze_words(words, 4, 0, NULL, error, sizeof(error));
	CHECK(report != NULL);
	PpuJson *free_pool = ppu_json_obj_get(report, "free");
	CHECK(free_pool != NULL && free_pool->count == 1);
	CHECK(free_pool->items[0]->number == 5);
	CHECK(!strcmp(ppu_json_string(ppu_json_obj_get(report, "confidence"), ""),
		      "static-conservative"));
	ppu_json_free(report);
}

static void test_pack(void)
{
	uint64_t pcs[] = {7616, 7617, 7618};
	uint64_t words[] = {0, PPU_NOP_WORD, PPU_RET_WORD};
	PpuBuffer data;
	char error[PPU_ERROR_SIZE] = {0};
	CHECK(ppu_pack_mapping(pcs, words, 3, 935, 7616, UINT32_C(0xef1d7647), false, &data, error,
			       sizeof(error)));
	CHECK(data.len == 24 + 3 * 8 + 4);
	CHECK(!memcmp(data.data, "ZXPPUUS1", 8));
	PpuUserProgram program;
	CHECK(ppu_pack_parse((unsigned char *)data.data, data.len, UINT32_C(0xef1d7647), false,
			     &program, error, sizeof(error)));
	CHECK(program.count == 3);
	CHECK(program.entry == 7616);
	CHECK(program.words[2] == PPU_RET_WORD);
	ppu_pack_program_free(&program);
	ppu_buf_free(&data);
}

static void test_sdk_parsers(void)
{
	const char *info = "firmware_crc=ef1d7647 version=00010001.00000001 abi=2\n"
			   "region=7616-8191 program=7616-8183 tramp=8184 "
			   "guard=8188-8191 trap=0080000017d80000\n"
			   "shadow_valid=0 attached=-1 entry=0 lease_left_ms=0 imask_owned=0\n"
			   "attaches=0 detaches=0 recovered=0 last_detach=none:0\n"
			   "hooks 10:0701000018380523:attach 935:040000280000041b:attach\n";
	PpuLabInfo parsed;
	char error[PPU_ERROR_SIZE] = {0};
	bool info_ok = ppu_lab_parse_info(info, &parsed, error, sizeof(error));
	if (!info_ok)
		fprintf(stderr, "info error: %s\n", error);
	CHECK(info_ok);
	if (!info_ok)
		return;
	CHECK(parsed.region[0] == 7616 && parsed.region[1] == 8191);
	CHECK(parsed.hook_count == 2);
	CHECK(parsed.hooks[1].attach);
	ppu_lab_info_free(&parsed);

	const char *commands[] = {"info"};
	char *script = ppu_lab_build_batch_script(commands, 1, "/sys/kernel/debug/zx279133-ppu-lab",
						  error, sizeof(error));
	CHECK(script != NULL);
	CHECK(strstr(script, "printf '%s' info") != NULL);
	free(script);

	const char *frame = "@@rc=0\npc=7616 0000000000000000 0000000000000000 "
			    "0000000000000000 0000000000000000\n@@end\n";
	const char *dump_commands[] = {"dump 7616 4"};
	PpuLabBatch batch;
	CHECK(ppu_lab_parse_batch(frame, dump_commands, 1, &batch, error, sizeof(error)));
	CHECK(batch.count == 1);
	CHECK(!strcmp(batch.items[0].output, "pc=7616 0000000000000000 0000000000000000 "
					     "0000000000000000 0000000000000000"));
	ppu_lab_batch_free(&batch);
}

int main(void)
{
	test_json();
	test_isa();
	test_explain();
	test_assembler();
	test_compiler();
	test_liveness();
	test_pack();
	test_sdk_parsers();
	if (failures) {
		fprintf(stderr, "%u unit test(s) failed\n", failures);
		return 1;
	}
	puts("core unit tests: 8 groups passed");
	return 0;
}
