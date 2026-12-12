// SPDX-License-Identifier: MIT
// Instruction-level PPU simulation, trace output, and hardware replay checks.

#define _POSIX_C_SOURCE 200809L
#include "sim.h"
#include "compiler.h"
#include "isa.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void sim_program_add(PpuSimProgram *program, uint64_t pc, uint64_t word)
{
	program->pcs = ppu_realloc(program->pcs, (program->count + 1) * sizeof(*program->pcs));
	program->words =
		ppu_realloc(program->words, (program->count + 1) * sizeof(*program->words));
	program->pcs[program->count] = pc;
	program->words[program->count] = word;
	program->count++;
	if (program->count == 1 || pc < program->origin)
		program->origin = pc;
}

void ppu_sim_program_free(PpuSimProgram *program)
{
	free(program->pcs);
	free(program->words);
	memset(program, 0, sizeof(*program));
}

static bool sim_json_word(PpuJson *value, uint64_t *word)
{
	if (!value)
		return false;
	if (value->type == PPU_JSON_NUMBER && value->number >= 0) {
		if (value->text) {
			char *end = NULL;

			errno = 0;
			unsigned long long parsed = strtoull(value->text, &end, 10);

			if (!errno && end != value->text && !*end) {
				*word = (uint64_t)parsed;
				return true;
			}
		}
		*word = (uint64_t)value->number;
		return true;
	}
	if (value->type != PPU_JSON_STRING)
		return false;
	char *end = NULL;

	errno = 0;
	unsigned long long parsed = strtoull(value->text, &end, 0);

	if (errno || end == value->text || *end)
		return false;
	*word = (uint64_t)parsed;
	return true;
}

static bool sim_load_json_program(const char *path, PpuSimProgram *program, char *error,
				  size_t error_size)
{
	size_t length = 0;
	char *text = ppu_read_file(path, &length);

	if (!text) {
		snprintf(error, error_size, "%s", strerror(errno));
		return false;
	}
	PpuJson *mapping = ppu_json_parse(text, error, error_size);

	free(text);
	if (!mapping)
		return false;
	if (mapping->type != PPU_JSON_OBJECT) {
		ppu_json_free(mapping);
		snprintf(error, error_size, "program JSON must be a PC-to-word object");
		return false;
	}
	for (size_t index = 0; index < mapping->count; index++) {
		char *end = NULL;
		errno = 0;
		unsigned long long pc = strtoull(mapping->keys[index], &end, 0);
		uint64_t word = 0;

		if (errno || end == mapping->keys[index] || *end || pc >= 16384 ||
		    !sim_json_word(mapping->items[index], &word) || word >= PPU_WORD_LIMIT) {
			snprintf(error, error_size, "invalid program mapping entry '%s'",
				 mapping->keys[index]);
			ppu_json_free(mapping);
			return false;
		}
		sim_program_add(program, (uint64_t)pc, word);
	}
	ppu_json_free(mapping);
	return true;
}

static bool sim_load_binary_program(const char *path, uint64_t origin, PpuSimProgram *program,
				    char *error, size_t error_size)
{
	size_t length = 0;
	unsigned char *data = (unsigned char *)ppu_read_file(path, &length);

	if (!data) {
		snprintf(error, error_size, "%s", strerror(errno));
		return false;
	}
	if (length % 8) {
		free(data);
		snprintf(error, error_size, "raw program size must be a multiple of eight bytes");
		return false;
	}
	for (size_t index = 0; index < length / 8; index++) {
		const unsigned char *bytes = data + index * 8;
		uint64_t word = 0;

		for (size_t byte = 0; byte < 8; byte++)
			word = (word << 8) | bytes[byte];
		if (word >= PPU_WORD_LIMIT) {
			free(data);
			snprintf(error, error_size, "program word exceeds 59 bits");
			return false;
		}
		sim_program_add(program, origin + index, word);
	}
	free(data);
	return true;
}

static bool sim_file_has_suffix(const char *path, const char *suffix)
{
	size_t path_length = strlen(path);
	size_t suffix_length = strlen(suffix);

	return path_length >= suffix_length && !strcmp(path + path_length - suffix_length, suffix);
}

bool ppu_sim_load_program(const char *path, const char *unsafe_regs, bool have_origin,
			  uint64_t origin, PpuSimProgram *program, char *error, size_t error_size)
{
	(void)have_origin;
	memset(program, 0, sizeof(*program));
	program->origin = origin;
	if (sim_file_has_suffix(path, ".json"))
		return sim_load_json_program(path, program, error, error_size);
	if (sim_file_has_suffix(path, ".bin"))
		return sim_load_binary_program(path, origin, program, error, error_size);
	if (sim_file_has_suffix(path, ".c") || sim_file_has_suffix(path, ".ppuc")) {
		size_t length = 0;
		char *source = ppu_read_file(path, &length);

		if (!source) {
			snprintf(error, error_size, "%s", strerror(errno));
			return false;
		}
		char *registers = NULL;

		if (!unsafe_regs) {
			PpuBuffer list;

			ppu_buf_init(&list);
			for (int reg = 0; reg < 32; reg++)
				ppu_buf_printf(&list, "%sr%d", reg ? "," : "", reg);
			registers = ppu_buf_take(&list);
		}
		PpuCompileResult result;
		bool compiled =
			ppu_cc_compile(source, path, NULL, unsafe_regs ? unsafe_regs : registers,
				       &result, error, error_size);

		free(registers);
		free(source);
		if (!compiled)
			return false;
		for (size_t index = 0; index < result.assembly.count; index++)
			sim_program_add(program, result.assembly.items[index].pc,
					result.assembly.items[index].word);
		ppu_cc_result_free(&result);
		return true;
	}
	size_t length = 0;
	char *source = ppu_read_file(path, &length);

	if (!source) {
		snprintf(error, error_size, "%s", strerror(errno));
		return false;
	}
	PpuAssembly assembly;
	bool assembled = ppu_asm_assemble(source, origin, NULL, true, false, false, true, &assembly,
					  error, error_size);

	free(source);
	if (!assembled)
		return false;
	for (size_t index = 0; index < assembly.count; index++)
		sim_program_add(program, assembly.items[index].pc, assembly.items[index].word);
	ppu_asm_free(&assembly);
	return true;
}

void ppu_sim_state_init(PpuSimState *state)
{
	memset(state, 0, sizeof(*state));
	state->hook = -1;
}

static bool sim_context_array(PpuJson *value, uint32_t output[PPU_TRACE_CONTEXT_WORDS], char *error,
			      size_t error_size)
{
	if (!value || value->type != PPU_JSON_ARRAY || value->count != PPU_TRACE_CONTEXT_WORDS) {
		snprintf(error, error_size, "context must contain 129 words");
		return false;
	}
	for (size_t index = 0; index < PPU_TRACE_CONTEXT_WORDS; index++) {
		uint64_t word = 0;

		if (!sim_json_word(value->items[index], &word) || word > UINT32_MAX) {
			snprintf(error, error_size, "invalid context word %zu", index);
			return false;
		}
		output[index] = (uint32_t)word;
	}
	return true;
}

static void sim_store_metadata(PpuSimState *state, uint64_t offset, uint64_t value, size_t width);

static void sim_context_to_packet(PpuSimState *state)
{
	state->packet_len = 128;
	for (size_t index = 0; index < 32; index++) {
		uint32_t word = state->context[32 + index];

		state->packet[index * 4] = (unsigned char)(word >> 24);
		state->packet[index * 4 + 1] = (unsigned char)(word >> 16);
		state->packet[index * 4 + 2] = (unsigned char)(word >> 8);
		state->packet[index * 4 + 3] = (unsigned char)word;
	}
	for (size_t index = 0; index < 32; index++) {
		uint64_t offset = UINT64_C(0x1800) + index * 8;

		sim_store_metadata(state, offset, state->context[index], 4);
	}
}

static void sim_packet_to_context(PpuSimState *state)
{
	for (size_t index = 0; index < 32 && index * 4 + 4 <= state->packet_len; index++) {
		uint32_t word = ((uint32_t)state->packet[index * 4] << 24) |
				((uint32_t)state->packet[index * 4 + 1] << 16) |
				((uint32_t)state->packet[index * 4 + 2] << 8) |
				state->packet[index * 4 + 3];

		state->context[32 + index] = word;
	}
}

static int sim_hex_digit(char character)
{
	if (character >= '0' && character <= '9')
		return character - '0';
	if (character >= 'a' && character <= 'f')
		return character - 'a' + 10;
	if (character >= 'A' && character <= 'F')
		return character - 'A' + 10;
	return -1;
}

bool ppu_sim_set_packet_hex(PpuSimState *state, const char *hex, char *error, size_t error_size)
{
	PpuBuffer bytes;

	ppu_buf_init(&bytes);
	int high = -1;
	for (const char *cursor = hex; *cursor; cursor++) {
		if (isspace((unsigned char)*cursor) || *cursor == ':' || *cursor == '-')
			continue;
		int digit = sim_hex_digit(*cursor);

		if (digit < 0) {
			ppu_buf_free(&bytes);
			snprintf(error, error_size, "invalid hexadecimal packet");
			return false;
		}
		if (high < 0) {
			high = digit;
		} else {
			unsigned char byte = (unsigned char)((high << 4) | digit);

			ppu_buf_append(&bytes, &byte, 1);
			high = -1;
		}
	}
	if (high >= 0 || bytes.len > PPU_SIM_PACKET_MAX) {
		ppu_buf_free(&bytes);
		snprintf(error, error_size, "packet must contain complete bytes and fit %d bytes",
			 PPU_SIM_PACKET_MAX);
		return false;
	}
	memcpy(state->packet, bytes.data, bytes.len);
	state->packet_len = bytes.len;
	ppu_buf_free(&bytes);
	sim_packet_to_context(state);
	return true;
}

static bool sim_packet_array(PpuSimState *state, PpuJson *value, char *error, size_t error_size)
{
	if (!value || value->type != PPU_JSON_ARRAY || value->count > PPU_SIM_PACKET_MAX) {
		snprintf(error, error_size, "invalid packet array");
		return false;
	}
	for (size_t index = 0; index < value->count; index++) {
		uint64_t byte = 0;

		if (!sim_json_word(value->items[index], &byte) || byte > 255) {
			snprintf(error, error_size, "invalid packet byte %zu", index);
			return false;
		}
		state->packet[index] = (unsigned char)byte;
	}
	state->packet_len = value->count;
	sim_packet_to_context(state);
	return true;
}

static void sim_store_metadata(PpuSimState *state, uint64_t offset, uint64_t value, size_t width)
{
	if (width == 2 && (offset & 7) == 4)
		offset -= 2;
	for (size_t index = 0; index < width; index++) {
		size_t position = (size_t)offset + index;
		unsigned char shift = (unsigned char)(8 * (width - index - 1));

		state->metadata[position] = (unsigned char)(value >> shift);
		state->metadata_known[position] = true;
	}
	if (offset >= 0x1800 && offset <= 0x18fc) {
		uint64_t relative = offset - 0x1800;
		size_t word_index = (size_t)(relative / 8);
		size_t byte_index = (size_t)(relative % 8);

		if (word_index < 32 && byte_index + width <= 8) {
			uint32_t word = state->context[word_index];

			for (size_t index = 0; index < width; index++) {
				size_t context_byte = byte_index + index;
				unsigned int shift = (unsigned int)(24 - 8 * (context_byte % 4));
				uint32_t mask = UINT32_C(0xff) << shift;

				word = (word & ~mask) |
				       ((uint32_t)state->metadata[(size_t)offset + index] << shift);
			}
			state->context[word_index] = word;
		}
	}
}

static bool sim_load_metadata_object(PpuSimState *state, PpuJson *object, char *error,
				     size_t error_size)
{
	if (!object || object->type != PPU_JSON_OBJECT) {
		snprintf(error, error_size, "metadata must be an offset-to-word object");
		return false;
	}
	for (size_t index = 0; index < object->count; index++) {
		char *end = NULL;
		unsigned long long offset = strtoull(object->keys[index], &end, 0);
		uint64_t value = 0;

		if (errno || end == object->keys[index] || *end ||
		    offset + 4 > PPU_SIM_METADATA_SIZE ||
		    !sim_json_word(object->items[index], &value) || value > UINT32_MAX) {
			snprintf(error, error_size, "invalid metadata entry '%s'",
				 object->keys[index]);
			return false;
		}
		sim_store_metadata(state, (uint64_t)offset, value, 4);
	}
	return true;
}

bool ppu_sim_load_context(const char *path, PpuSimState *state, char *error, size_t error_size)
{
	size_t length = 0;
	char *text = ppu_read_file(path, &length);

	if (!text) {
		snprintf(error, error_size, "%s", strerror(errno));
		return false;
	}
	PpuJson *record = ppu_json_parse(text, error, error_size);

	free(text);
	if (!record)
		return false;
	if (record->type != PPU_JSON_OBJECT) {
		ppu_json_free(record);
		snprintf(error, error_size, "context JSON must be an object");
		return false;
	}
	PpuJson *words = ppu_json_obj_get(record, "words");

	if (!words)
		words = ppu_json_obj_get(record, "initial_context");
	if (words) {
		if (!sim_context_array(words, state->context, error, error_size))
			goto fail;
		sim_context_to_packet(state);
	}
	PpuJson *registers = ppu_json_obj_get(record, "registers");

	if (registers) {
		if (registers->type != PPU_JSON_OBJECT) {
			snprintf(error, error_size, "registers must be an object");
			goto fail;
		}
		for (size_t index = 0; index < registers->count; index++) {
			const char *name = registers->keys[index];
			uint64_t value = 0;

			if (strlen(name) < 2 || name[0] != 'r' ||
			    !sim_json_word(registers->items[index], &value) || value > UINT32_MAX) {
				snprintf(error, error_size, "invalid register entry '%s'", name);
				goto fail;
			}
			char *end = NULL;
			unsigned long reg = strtoul(name + 1, &end, 10);

			if (*end || reg >= 64) {
				snprintf(error, error_size, "invalid register entry '%s'", name);
				goto fail;
			}
			state->context[64 + reg] = (uint32_t)value;
		}
	}
	PpuJson *packet = ppu_json_obj_get(record, "packet");

	if (packet) {
		bool packet_ok =
			packet->type == PPU_JSON_STRING
				? ppu_sim_set_packet_hex(state, packet->text, error, error_size)
				: sim_packet_array(state, packet, error, error_size);

		if (!packet_ok)
			goto fail;
	}
	PpuJson *metadata = ppu_json_obj_get(record, "metadata");

	if (metadata && !sim_load_metadata_object(state, metadata, error, error_size))
		goto fail;
	PpuJson *hook = ppu_json_obj_get(record, "hook");
	uint64_t hook_value = 0;

	if (hook && sim_json_word(hook, &hook_value) && hook_value <= 16383)
		state->hook = (int)hook_value;
	ppu_json_free(record);
	return true;
fail:
	ppu_json_free(record);
	return false;
}

static uint32_t sim_field_mask(unsigned int width)
{
	return width >= 32 ? UINT32_MAX : ((UINT32_C(1) << width) - 1);
}

static uint32_t sim_get_field(uint32_t value, unsigned int lsb, unsigned int width)
{
	if (!width)
		return 0;
	return (value >> lsb) & sim_field_mask(width);
}

static uint32_t sim_put_field(uint32_t old, unsigned int lsb, unsigned int width, uint32_t value)
{
	uint32_t mask = sim_field_mask(width);

	if (width == 32)
		return value & mask;
	return (old & ~(mask << lsb)) | ((value & mask) << lsb);
}

static uint32_t sim_read_register(const PpuSimState *state, uint64_t reg)
{
	return state->context[64 + reg];
}

static void sim_write_register(PpuSimState *state, uint64_t reg, uint32_t value)
{
	state->context[64 + reg] = value;
}

static bool sim_packet_read(PpuSimState *state, uint64_t offset, unsigned char *output,
			    size_t width)
{
	if (offset > state->packet_len || width > state->packet_len - offset)
		return false;
	memcpy(output, state->packet + offset, width);
	return true;
}

static bool sim_packet_write(PpuSimState *state, uint64_t offset, const unsigned char *input,
			     size_t width)
{
	if (offset > state->packet_len || width > state->packet_len - offset)
		return false;
	memcpy(state->packet + offset, input, width);
	sim_packet_to_context(state);
	return true;
}

static bool sim_metadata_read(const PpuSimState *state, uint64_t offset, uint32_t *output)
{
	if (offset + 4 > PPU_SIM_METADATA_SIZE)
		return false;
	uint32_t value = 0;

	for (size_t index = 0; index < 4; index++) {
		size_t position = (size_t)offset + index;

		if (!state->metadata_known[position])
			return false;
		value = (value << 8) | state->metadata[position];
	}
	*output = value;
	return true;
}

static bool sim_compare(const PpuDecoded *decoded, uint32_t value)
{
	if (!decoded->has_condition)
		return decoded->neq ? value != decoded->fields.imm16
				    : value == decoded->fields.imm16;
	if (!strcmp(decoded->fields.condition, "gt"))
		return value > decoded->fields.imm16;
	if (!strcmp(decoded->fields.condition, "ge"))
		return value >= decoded->fields.imm16;
	if (!strcmp(decoded->fields.condition, "lt"))
		return value < decoded->fields.imm16;
	if (!strcmp(decoded->fields.condition, "le"))
		return value <= decoded->fields.imm16;
	return false;
}

static bool sim_execute(PpuSimState *state, uint64_t word, int pc, uint64_t *next_pc, char *action,
			char *message, size_t message_size)
{
	PpuDecoded decoded = ppu_isa_decode(word);
	PpuFields *fields = &decoded.fields;

	snprintf(action, 32, "next");
	*next_pc = (uint64_t)pc + 1;
	if (word >= PPU_WORD_LIMIT) {
		snprintf(message, message_size, "word exceeds 59 bits");
		snprintf(action, 32, "unsupported");
		return false;
	}
	if (word == PPU_TRAP_WORD) {
		snprintf(action, 32, "trap");
		return true;
	}
	if (!strcmp(decoded.family, "nop"))
		return true;
	if (!strcmp(decoded.family, "jmp")) {
		*next_pc = fields->target_pc;
		if (fields->target_pc == 4286)
			snprintf(action, 32, "drop");
		else
			snprintf(action, 32, "next");
		return true;
	}
	if (!strcmp(decoded.family, "jr")) {
		snprintf(action, 32, "ret_hook");
		return true;
	}
	if (!strcmp(decoded.family, "cbr")) {
		if (strcmp(decoded.confidence, "confirmed")) {
			snprintf(action, 32, "unsupported");
			snprintf(message, message_size, "partial CBR condition at PC %d", pc);
			return false;
		}
		uint32_t value =
			sim_get_field(sim_read_register(state, fields->src_reg),
				      (unsigned int)fields->src_bit, (unsigned int)fields->width);

		if (sim_compare(&decoded, value))
			*next_pc = fields->target_pc;
		return true;
	}
	if (!strcmp(decoded.family, "breg_branch")) {
		uint32_t value = sim_read_register(state, fields->src_reg);

		*next_pc =
			(value & (UINT32_C(1) << fields->src_bit)) ? fields->yes_pc : fields->no_pc;
		return true;
	}
	if (!strcmp(decoded.family, "movi")) {
		uint32_t old = sim_read_register(state, fields->dst_reg);
		uint32_t value =
			fields->mode4 == 8
				? fields->imm16
				: sim_put_field(old, (unsigned int)fields->dst_bit,
						(unsigned int)fields->width, fields->imm16);

		sim_write_register(state, fields->dst_reg, value);
		return true;
	}
	if (!strcmp(decoded.family, "movi_clear")) {
		if (decoded.pair_clear) {
			if (!fields->dst_reg)
				return false;
			sim_write_register(state, fields->dst_reg - 1, 0);
			sim_write_register(state, fields->dst_reg, 0);
		} else {
			uint32_t old = sim_read_register(state, fields->dst_reg);

			sim_write_register(state, fields->dst_reg,
					   sim_put_field(old, (unsigned int)fields->dst_bit,
							 (unsigned int)fields->width, 0));
		}
		return true;
	}
	if (!strcmp(decoded.family, "mov")) {
		sim_write_register(state, fields->dst_reg,
				   sim_read_register(state, fields->src_reg));
		return true;
	}
	if (!strcmp(decoded.family, "alu_imm")) {
		if (strcmp(decoded.confidence, "confirmed")) {
			snprintf(action, 32, "unsupported");
			snprintf(message, message_size, "partial ALU immediate form at PC %d", pc);
			return false;
		}
		unsigned int width = (unsigned int)fields->width;
		uint32_t mask = sim_field_mask(width);
		uint32_t source = sim_get_field(sim_read_register(state, fields->src_reg),
						(unsigned int)fields->src_bit, width);
		uint32_t value = decoded.subtract ? source - (uint32_t)fields->imm12
						  : source + (uint32_t)fields->imm12;
		uint32_t old = sim_read_register(state, fields->dst_reg);

		sim_write_register(
			state, fields->dst_reg,
			sim_put_field(old, (unsigned int)fields->dst_bit, width, value & mask));
		return true;
	}
	if (!strcmp(decoded.family, "alu_add")) {
		uint32_t destination = sim_read_register(state, fields->dst_reg);
		uint32_t left = sim_get_field(destination, 0, 8);
		uint32_t right = sim_get_field(sim_read_register(state, fields->src_reg),
					       (unsigned int)fields->src_bit, 8);
		uint32_t value = sim_put_field(destination, (unsigned int)fields->dst_bit, 8,
					       (uint8_t)(left + right));

		sim_write_register(state, fields->dst_reg, value);
		return true;
	}
	if (!strcmp(decoded.family, "xor_r") || !strcmp(decoded.family, "and_r")) {
		uint32_t left = sim_read_register(state, fields->src_reg);
		uint32_t right = sim_read_register(state, fields->src_b_reg);
		uint32_t value = !strcmp(decoded.family, "xor_r") ? left ^ right : left & right;

		sim_write_register(state, fields->dst_reg, value);
		return true;
	}
	if (!strcmp(decoded.family, "mov_x") || !strcmp(decoded.family, "copy")) {
		uint32_t source =
			sim_get_field(sim_read_register(state, fields->src_reg),
				      (unsigned int)fields->src_bit, (unsigned int)fields->width);
		uint32_t old = fields->mode4 == 8 ? 0 : sim_read_register(state, fields->dst_reg);
		uint32_t value = sim_put_field(old, (unsigned int)fields->dst_bit,
					       (unsigned int)fields->width, source);

		sim_write_register(state, fields->dst_reg, value);
		return true;
	}
	if (!strcmp(decoded.family, "ld_pkt")) {
		unsigned int width = (unsigned int)fields->width_bytes;
		uint64_t offset = 0;

		if (width == 8)
			offset = (fields->offset & 0xff) >> 1;
		else if (width == 1 || width == 2 || width == 4)
			offset = ((sim_read_register(state, 6) >> 16) & 0xff) +
				 ((fields->offset & 0x7f) >> 1);
		else {
			snprintf(action, 32, "unsupported");
			snprintf(message, message_size, "unverified LD_PKT width %u at PC %d",
				 width, pc);
			return false;
		}
		unsigned char bytes[8] = {0};

		if (!sim_packet_read(state, offset, bytes, width)) {
			snprintf(action, 32, "input-error");
			snprintf(message, message_size,
				 "packet load at 0x%" PRIx64 " exceeds input", offset);
			return false;
		}
		uint64_t value = 0;

		for (unsigned int index = 0; index < width; index++)
			value = (value << 8) | bytes[index];
		if (width == 8) {
			if (!fields->dst_reg) {
				snprintf(action, 32, "input-error");
				snprintf(message, message_size, "LD_PKT width 8 requires r1..r31");
				return false;
			}
			sim_write_register(state, fields->dst_reg - 1, (uint32_t)(value >> 32));
			sim_write_register(state, fields->dst_reg, (uint32_t)value);
		} else {
			uint32_t old = width == 1 ? sim_read_register(state, fields->dst_reg) : 0;
			uint32_t mask = sim_field_mask(width * 8);

			sim_write_register(state, fields->dst_reg,
					   (old & ~mask) | ((uint32_t)value & mask));
		}
		return true;
	}
	if (!strcmp(decoded.family, "ld_meta")) {
		uint32_t value = 0;

		if (!sim_metadata_read(state, fields->meta_addr, &value)) {
			snprintf(action, 32, "input-error");
			snprintf(message, message_size,
				 "metadata load 0x%" PRIx64 " has no supplied initial value",
				 fields->meta_addr);
			return false;
		}
		sim_write_register(state, fields->dst_reg, value);
		return true;
	}
	if (!strcmp(decoded.family, "st_meta")) {
		uint64_t source = fields->src_reg;
		uint32_t value = fields->width == 16
					 ? sim_get_field(sim_read_register(state, source),
							 (unsigned int)fields->src_bit, 16)
					 : sim_read_register(state, source);

		sim_store_metadata(state, fields->meta_addr, value, fields->width == 16 ? 2 : 4);
		return true;
	}
	if (!strcmp(decoded.family, "st_pkt_reg")) {
		uint64_t reg = 0;

		if (!ppu_isa_decode_st_pkt16(word, &reg)) {
			snprintf(action, 32, "unsupported");
			snprintf(message, message_size, "unverified packet-store form at PC %d",
				 pc);
			return false;
		}
		uint32_t base = sim_read_register(state, 6) & 0xff;
		uint16_t value = (uint16_t)sim_read_register(state, reg);
		unsigned char bytes[2] = {(unsigned char)(value >> 8), (unsigned char)value};

		if (!sim_packet_write(state, base + 14, bytes, sizeof(bytes))) {
			snprintf(action, 32, "input-error");
			snprintf(message, message_size, "packet store exceeds supplied packet");
			return false;
		}
		return true;
	}
	if (!strcmp(decoded.family, "key_copy")) {
		unsigned int width = (unsigned int)fields->width_bytes;
		uint32_t value = sim_get_field(sim_read_register(state, fields->src_reg),
					       (unsigned int)fields->src_bit, width * 8);

		if (width > PPU_SIM_KEY_MAX) {
			snprintf(action, 32, "unsupported");
			snprintf(message, message_size,
				 "key copy width exceeds simulator key buffer");
			return false;
		}
		for (unsigned int index = 0; index < width; index++) {
			state->key[index] = (unsigned char)(value >> (8 * (width - index - 1)));
			state->key_known[index] = true;
		}
		return true;
	}
	if (!strcmp(decoded.family, "commit_eop")) {
		snprintf(action, 32, "commit");
		return true;
	}
	snprintf(action, 32, "unsupported");
	snprintf(message, message_size, "instruction family '%s' at PC %d is not hardware-verified",
		 decoded.family, pc);
	return false;
}

static bool sim_program_word(const PpuSimProgram *program, uint64_t pc, uint64_t *word)
{
	for (size_t index = 0; index < program->count; index++)
		if (program->pcs[index] == pc) {
			*word = program->words[index];
			return true;
		}
	return false;
}

static void sim_trace_step(PpuTrace *trace, int index, int pc, uint64_t word, int next_pc,
			   const PpuSimState *state, const uint32_t before[PPU_TRACE_CONTEXT_WORDS])
{
	PpuTraceStep step = {0};

	step.index = index;
	step.pc = pc;
	step.word = word;
	step.next_pc = next_pc;
	memcpy(step.before, before, sizeof(step.before));
	memcpy(step.after, state->context, sizeof(step.after));
	memset(step.before_known, 1, sizeof(step.before_known));
	memset(step.after_known, 1, sizeof(step.after_known));
	ppu_trace_add_step(trace, &step);
}

bool ppu_sim_run(const PpuSimProgram *program, PpuSimState *state, uint64_t trampoline,
		 size_t max_steps, PpuSimResult *result, char *error, size_t error_size)
{
	memset(result, 0, sizeof(*result));
	result->state = *state;
	result->trace.source = ppu_strdup("<sim>");
	result->trace.stop = ppu_strdup("running");
	result->trace.entry = (int)program->origin;
	result->trace.has_entry = true;
	result->trace.hook = state->hook;
	result->trace.has_hook = state->hook >= 0;
	memcpy(result->trace.initial, state->context, sizeof(result->trace.initial));
	int pc = state->hook >= 0 && (uint64_t)state->hook != program->origin
			 ? state->hook
			 : (int)program->origin;
	uint32_t before[PPU_TRACE_CONTEXT_WORDS];

	if (state->hook >= 0 && (uint64_t)state->hook != program->origin) {
		memcpy(before, result->state.context, sizeof(before));
		sim_trace_step(&result->trace, 0, state->hook,
			       ppu_enc_jmp(program->origin, (uint64_t)state->hook),
			       (int)program->origin, &result->state, before);
		result->steps++;
		pc = (int)program->origin;
	}
	for (;;) {
		if (result->steps >= max_steps) {
			snprintf(result->action, sizeof(result->action), "loop-limit");
			snprintf(result->message, sizeof(result->message),
				 "simulation stopped after %zu instructions", max_steps);
			break;
		}
		uint64_t word = 0;

		if (!sim_program_word(program, (uint64_t)pc, &word)) {
			snprintf(result->action, sizeof(result->action), "outside-program");
			snprintf(result->message, sizeof(result->message),
				 "no program word at PC %d", pc);
			break;
		}
		memcpy(before, result->state.context, sizeof(before));
		uint64_t next_pc = (uint64_t)pc + 1;
		char action[32] = "next";
		char message[PPU_ERROR_SIZE] = {0};
		bool known = sim_execute(&result->state, word, pc, &next_pc, action, message,
					 sizeof(message));

		if (!strcmp(action, "next") && !known) {
			snprintf(action, sizeof(action), "unsupported");
			if (!message[0])
				snprintf(message, sizeof(message), "unknown instruction at PC %d",
					 pc);
		}
		if (!strcmp(action, "next") && next_pc == trampoline)
			snprintf(action, sizeof(action), "ret_hook");
		sim_trace_step(&result->trace, (int)result->steps, pc, word, (int)next_pc,
			       &result->state, before);
		result->steps++;
		result->pc = (int)next_pc;
		snprintf(result->action, sizeof(result->action), "%s", action);
		snprintf(result->message, sizeof(result->message), "%s", message);
		if (strcmp(action, "next"))
			break;
		pc = (int)next_pc;
		if (pc < 0 || pc >= 16384) {
			snprintf(result->action, sizeof(result->action), "outside-program");
			snprintf(result->message, sizeof(result->message),
				 "next PC %d is out of range", pc);
			break;
		}
	}
	free(result->trace.stop);
	result->trace.stop = ppu_strdup(result->action);
	result->trace.rc = !strcmp(result->action, "unsupported") ||
					   !strcmp(result->action, "input-error") ||
					   !strcmp(result->action, "outside-program") ||
					   !strcmp(result->action, "loop-limit")
				   ? 2
				   : 0;
	*state = result->state;
	(void)error;
	(void)error_size;
	return true;
}

void ppu_sim_result_free(PpuSimResult *result)
{
	ppu_trace_clear(&result->trace);
	memset(result, 0, sizeof(*result));
}

bool ppu_sim_write_trace(const PpuSimResult *result, const char *path, char *error,
			 size_t error_size)
{
	FILE *stream = fopen(path, "w");

	if (!stream) {
		snprintf(error, error_size, "%s", strerror(errno));
		return false;
	}
	fprintf(stream, "trace hook=%d entry=%d me=0 dbg=0 ctx", result->trace.hook,
		result->trace.entry);
	for (size_t index = 0; index < PPU_TRACE_CONTEXT_WORDS; index++)
		fprintf(stream, " %08x", result->trace.initial[index]);
	fputc('\n', stream);
	for (size_t index = 0; index < result->trace.count; index++) {
		const PpuTraceStep *step = &result->trace.steps[index];

		fprintf(stream, "s=%d pc=%d w=%016" PRIx64 " next=%d", step->index, step->pc,
			step->word, step->next_pc);
		for (size_t word = 0; word < PPU_TRACE_CONTEXT_WORDS; word++)
			if (step->before[word] != step->after[word])
				fprintf(stream, " c%zu=%x", word, step->after[word]);
		fputc('\n', stream);
	}
	fprintf(stream, "end rc=%d me=0 steps=%zu stop=%s resumed=0 final=0 us=0\n",
		result->trace.rc, result->trace.count, result->trace.stop);
	bool failed = ferror(stream);

	if (fclose(stream))
		failed = true;
	if (failed) {
		snprintf(error, error_size, "cannot write trace %s", path);
		return false;
	}
	return true;
}

static void sim_print_hex(PpuBuffer *buffer, const unsigned char *data, size_t length)
{
	static const char digits[] = "0123456789abcdef";

	for (size_t index = 0; index < length; index++) {
		ppu_buf_putc(buffer, digits[data[index] >> 4]);
		ppu_buf_putc(buffer, digits[data[index] & 15]);
	}
}

static PpuJson *sim_json_result(const PpuSimResult *result)
{
	PpuJson *output = ppu_json_new(PPU_JSON_OBJECT);

	ppu_json_add(output, "action", ppu_json_string_new(result->action));
	ppu_json_add(output, "steps", ppu_json_int_new((int64_t)result->steps));
	ppu_json_add(output, "pc", ppu_json_int_new(result->pc));
	if (result->message[0])
		ppu_json_add(output, "message", ppu_json_string_new(result->message));
	PpuJson *registers = ppu_json_new(PPU_JSON_OBJECT);

	for (size_t index = 0; index < 64; index++) {
		char name[8];
		char value[16];

		snprintf(name, sizeof(name), "r%zu", index);
		snprintf(value, sizeof(value), "0x%08x", result->state.context[64 + index]);
		ppu_json_add(registers, name, ppu_json_string_new(value));
	}
	ppu_json_add(output, "registers", registers);
	PpuBuffer packet;

	ppu_buf_init(&packet);
	sim_print_hex(&packet, result->state.packet, result->state.packet_len);
	ppu_json_add(output, "packet", ppu_json_string_new(packet.data ? packet.data : ""));
	ppu_buf_free(&packet);
	PpuJson *metadata = ppu_json_new(PPU_JSON_OBJECT);

	for (size_t offset = 0; offset + 4 <= PPU_SIM_METADATA_SIZE; offset += 4) {
		bool known = true;
		uint32_t value = 0;

		for (size_t index = 0; index < 4; index++)
			known &= result->state.metadata_known[offset + index];
		if (!known)
			continue;
		for (size_t index = 0; index < 4; index++)
			value = (value << 8) | result->state.metadata[offset + index];
		char name[16];

		snprintf(name, sizeof(name), "0x%zx", offset);
		ppu_json_add(metadata, name, ppu_json_int_new(value));
	}
	ppu_json_add(output, "metadata", metadata);
	return output;
}

static void sim_print_result(const PpuSimResult *result)
{
	printf("action=%s steps=%zu pc=%d\n", result->action, result->steps, result->pc);
	if (result->message[0])
		printf("message=%s\n", result->message);
	for (size_t index = 0; index < 64; index++)
		printf("r%zu=0x%08x%c", index, result->state.context[64 + index],
		       (index & 3) == 3 ? '\n' : ' ');
	printf("packet=");
	for (size_t index = 0; index < result->state.packet_len; index++)
		printf("%02x", result->state.packet[index]);
	putchar('\n');
	bool any = false;

	for (size_t offset = 0; offset + 4 <= PPU_SIM_METADATA_SIZE; offset += 4) {
		bool known = true;
		uint32_t value = 0;

		for (size_t index = 0; index < 4; index++)
			known &= result->state.metadata_known[offset + index];
		if (!known)
			continue;
		for (size_t index = 0; index < 4; index++)
			value = (value << 8) | result->state.metadata[offset + index];
		printf("metadata[0x%zx]=0x%08x\n", offset, value);
		any = true;
	}
	if (!any)
		puts("metadata=(none supplied)");
}

static bool sim_replay_step(const PpuTraceStep *step, char *message, size_t message_size)
{
	bool known = true;

	for (size_t index = 0; index < PPU_TRACE_CONTEXT_WORDS; index++)
		known &= step->before_known[index];
	if (!known) {
		snprintf(message, message_size, "initial context is unknown");
		return false;
	}
	PpuSimState state;

	ppu_sim_state_init(&state);
	memcpy(state.context, step->before, sizeof(state.context));
	sim_context_to_packet(&state);
	uint64_t next_pc = 0;
	char action[32] = {0};

	if (!sim_execute(&state, step->word, step->pc, &next_pc, action, message, message_size))
		return false;
	if (next_pc != (uint64_t)step->next_pc) {
		snprintf(message, message_size, "next PC %d, expected %d", (int)next_pc,
			 step->next_pc);
		return false;
	}
	for (size_t index = 0; index < PPU_TRACE_CONTEXT_WORDS; index++) {
		if (step->after_known[index] && state.context[index] != step->after[index]) {
			snprintf(message, message_size, "context word %zu 0x%08x, expected 0x%08x",
				 index, state.context[index], step->after[index]);
			return false;
		}
	}
	return true;
}

static PpuJson *sim_replay_json(size_t total, size_t matched, size_t unsupported, size_t mismatched)
{
	PpuJson *output = ppu_json_new(PPU_JSON_OBJECT);

	ppu_json_add(output, "steps", ppu_json_int_new((int64_t)total));
	ppu_json_add(output, "matched", ppu_json_int_new((int64_t)matched));
	ppu_json_add(output, "unsupported", ppu_json_int_new((int64_t)unsupported));
	ppu_json_add(output, "mismatched", ppu_json_int_new((int64_t)mismatched));
	return output;
}

int ppu_sim_replay_files(char *const *paths, size_t count, bool json)
{
	size_t total = 0;
	size_t matched = 0;
	size_t unsupported = 0;
	size_t mismatched = 0;
	char error[PPU_ERROR_SIZE] = {0};

	for (size_t file = 0; file < count; file++) {
		char *text = ppu_trace_read_file(paths[file], error, sizeof(error));

		if (!text) {
			fprintf(stderr, "sim: error: %s: %s\n", paths[file], error);
			return 2;
		}
		PpuTrace *traces = NULL;
		size_t trace_count = 0;

		if (!ppu_trace_parse(text, paths[file], "auto", &traces, &trace_count, error,
				     sizeof(error))) {
			fprintf(stderr, "sim: error: %s: %s\n", paths[file], error);
			free(text);
			return 2;
		}
		free(text);
		for (size_t trace_index = 0; trace_index < trace_count; trace_index++) {
			PpuTrace *trace = &traces[trace_index];

			for (size_t index = 0; index < trace->count; index++) {
				PpuTraceStep *step = &trace->steps[index];
				char message[PPU_ERROR_SIZE] = {0};
				bool same = sim_replay_step(step, message, sizeof(message));

				total++;
				if (same) {
					matched++;
				} else if (!strncmp(message, "next PC", 7) ||
					   !strncmp(message, "context word", 12)) {
					mismatched++;
					if (mismatched <= 10)
						fprintf(stderr, "sim: mismatch %s s=%d pc=%d: %s\n",
							paths[file], step->index, step->pc,
							message);
				} else {
					unsupported++;
					if (unsupported <= 10)
						fprintf(stderr,
							"sim: unsupported %s s=%d pc=%d: %s\n",
							paths[file], step->index, step->pc,
							message);
				}
			}
		}
		ppu_trace_free(traces, trace_count);
	}
	if (json) {
		PpuJson *output = sim_replay_json(total, matched, unsupported, mismatched);
		char *text = ppu_json_pretty(output);

		puts(text);
		free(text);
		ppu_json_free(output);
	} else {
		printf("replay: %zu steps, %zu matched, %zu unsupported, %zu mismatched\n", total,
		       matched, unsupported, mismatched);
	}
	return mismatched ? 1 : 0;
}

static bool sim_parse_size(const char *text, size_t *value)
{
	char *end = NULL;
	unsigned long long parsed = strtoull(text, &end, 0);

	if (!*text || *end || !parsed || parsed > SIZE_MAX)
		return false;
	*value = (size_t)parsed;
	return true;
}

int ppu_sim_cli(int argc, char **argv)
{
	const char *program_path = NULL;
	const char *context_path = NULL;
	const char *trace_path = NULL;
	const char *packet_hex = NULL;
	char **replay_paths = ppu_calloc((size_t)argc + 1, sizeof(*replay_paths));
	size_t replay_count = 0;
	bool have_origin = false;
	bool have_hook = false;
	bool json = false;
	uint64_t origin = 0;
	int hook = -1;
	size_t max_steps = 100000;
	char error[PPU_ERROR_SIZE] = {0};
	PpuRegion region;
	int status = 2;

	if (!ppu_asm_load_abi(NULL, &region, error, sizeof(error))) {
		fprintf(stderr, "sim: error: %s\n", error);
		goto done;
	}
	origin = region.first;
	for (int index = 0; index < argc; index++) {
		const char *option = argv[index];

		if (!strcmp(option, "--context")) {
			if (++index >= argc)
				goto usage;
			context_path = argv[index];
		} else if (!strcmp(option, "--trace")) {
			if (++index >= argc)
				goto usage;
			trace_path = argv[index];
		} else if (!strcmp(option, "--packet")) {
			if (++index >= argc)
				goto usage;
			packet_hex = argv[index];
		} else if (!strcmp(option, "--hook")) {
			if (++index >= argc)
				goto usage;
			char *end = NULL;
			long value = strtol(argv[index], &end, 0);

			if (!*argv[index] || *end || value < 0 || value >= 16384)
				goto usage;
			hook = (int)value;
			have_hook = true;
		} else if (!strcmp(option, "--origin")) {
			if (++index >= argc)
				goto usage;
			char *end = NULL;
			unsigned long long value = strtoull(argv[index], &end, 0);

			if (!*argv[index] || *end || value >= 16384)
				goto usage;
			origin = value;
			have_origin = true;
		} else if (!strcmp(option, "--max-steps")) {
			if (++index >= argc || !sim_parse_size(argv[index], &max_steps))
				goto usage;
		} else if (!strcmp(option, "--json")) {
			json = true;
		} else if (!strcmp(option, "--replay")) {
			if (++index >= argc)
				goto usage;
			replay_paths[replay_count++] = argv[index];
		} else if (option[0] != '-') {
			program_path = option;
		} else {
			goto usage;
		}
	}
	if (replay_count) {
		status = ppu_sim_replay_files(replay_paths, replay_count, json);
		goto done;
	}
	if (!program_path || (context_path && packet_hex)) {
	usage:
		fprintf(stderr,
			"usage: ppu sim PROGRAM [--context FILE | --packet HEX] [--trace FILE] "
			"[--hook N] [--origin N] [--max-steps N] [--json]\n"
			"       ppu sim --replay TRACE [--replay TRACE ...] [--json]\n");
		goto done;
	}
	PpuSimProgram program;
	PpuSimState state;
	PpuSimResult result;

	if (!ppu_sim_load_program(program_path, NULL, have_origin, origin, &program, error,
				  sizeof(error))) {
		fprintf(stderr, "sim: error: %s\n", error);
		goto done;
	}
	ppu_sim_state_init(&state);
	if (context_path && !ppu_sim_load_context(context_path, &state, error, sizeof(error))) {
		fprintf(stderr, "sim: error: %s\n", error);
		ppu_sim_program_free(&program);
		goto done;
	}
	if (packet_hex && !ppu_sim_set_packet_hex(&state, packet_hex, error, sizeof(error))) {
		fprintf(stderr, "sim: error: %s\n", error);
		ppu_sim_program_free(&program);
		goto done;
	}
	if (have_hook)
		state.hook = hook;
	if (!ppu_sim_run(&program, &state, region.last - 7, max_steps, &result, error,
			 sizeof(error))) {
		fprintf(stderr, "sim: error: %s\n", error);
		ppu_sim_program_free(&program);
		goto done;
	}
	ppu_sim_program_free(&program);
	if (trace_path && !ppu_sim_write_trace(&result, trace_path, error, sizeof(error))) {
		fprintf(stderr, "sim: error: %s\n", error);
		ppu_sim_result_free(&result);
		goto done;
	}
	if (json) {
		PpuJson *output = sim_json_result(&result);
		char *text = ppu_json_pretty(output);

		puts(text);
		free(text);
		ppu_json_free(output);
	} else {
		sim_print_result(&result);
	}
	status = result.trace.rc ? 1 : 0;
	ppu_sim_result_free(&result);
done:
	free(replay_paths);
	return status;
}
