// SPDX-License-Identifier: MIT
// Raw, JSONL, and JSON-object hardware trace parsing for offline tools.

#define _POSIX_C_SOURCE 200809L
#include "trace.h"
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool trace_fail(char *error, size_t error_size, const char *format, ...)
{
	va_list arguments;

	if (!error || !error_size)
		return false;
	va_start(arguments, format);
	vsnprintf(error, error_size, format, arguments);
	va_end(arguments);
	return false;
}

void ppu_trace_clear(PpuTrace *trace)
{
	free(trace->source);
	free(trace->trace_id);
	free(trace->stop);
	free(trace->steps);
	memset(trace, 0, sizeof(*trace));
}

void ppu_trace_free(PpuTrace *traces, size_t count)
{
	if (!traces)
		return;
	for (size_t index = 0; index < count; index++)
		ppu_trace_clear(&traces[index]);
	free(traces);
}

void ppu_trace_add_step(PpuTrace *trace, const PpuTraceStep *step)
{
	if (trace->count == trace->cap) {
		trace->cap = trace->cap ? trace->cap * 2 : 64;
		trace->steps = ppu_realloc(trace->steps, trace->cap * sizeof(*trace->steps));
	}
	trace->steps[trace->count++] = *step;
}

static bool json_integer(PpuJson *value, uint64_t *output)
{
	if (!value)
		return false;
	if (value->type == PPU_JSON_NUMBER) {
		if (value->text) {
			char *end = NULL;

			errno = 0;
			unsigned long long parsed = strtoull(value->text, &end, 10);

			if (!errno && end != value->text && !*end) {
				*output = (uint64_t)parsed;
				return true;
			}
		}
		/* Accept only exact non-negative integers that fit in 64 bits (rejects NaN too). */
		if (!(value->number >= 0.0 && value->number < 18446744073709551616.0))
			return false;
		uint64_t integer = (uint64_t)value->number;

		if ((double)integer != value->number)
			return false;
		*output = integer;
		return true;
	}
	if (value->type != PPU_JSON_STRING)
		return false;
	char *end = NULL;

	errno = 0;
	unsigned long long parsed = strtoull(value->text, &end, 0);

	if (errno || end == value->text || *end)
		return false;
	*output = (uint64_t)parsed;
	return true;
}

static bool trace_context(PpuJson *value, uint32_t output[PPU_TRACE_CONTEXT_WORDS],
			  bool known[PPU_TRACE_CONTEXT_WORDS], char *error, size_t error_size)
{
	if (!value || value->type != PPU_JSON_ARRAY || value->count != PPU_TRACE_CONTEXT_WORDS)
		return trace_fail(error, error_size, "trace context must contain 129 words");
	for (size_t index = 0; index < PPU_TRACE_CONTEXT_WORDS; index++) {
		uint64_t word = 0;

		if (!json_integer(value->items[index], &word) || word > UINT32_MAX)
			return trace_fail(error, error_size, "invalid trace context word %zu",
					  index);
		output[index] = (uint32_t)word;
		known[index] = true;
	}
	return true;
}

static bool trace_json_metadata(PpuTrace *trace, PpuJson *record, char *error, size_t error_size)
{
	uint64_t number = 0;

	if (json_integer(ppu_json_obj_get(record, "hook"), &number)) {
		trace->hook = (int)number;
		trace->has_hook = true;
	}
	if (json_integer(ppu_json_obj_get(record, "entry"), &number)) {
		trace->entry = (int)number;
		trace->has_entry = true;
	}
	if (json_integer(ppu_json_obj_get(record, "me"), &number))
		trace->me = (int)number;
	if (json_integer(ppu_json_obj_get(record, "dbg"), &number))
		trace->dbg = (int)number;
	if (json_integer(ppu_json_obj_get(record, "rc"), &number))
		trace->rc = (int)number;
	if (json_integer(ppu_json_obj_get(record, "resumed"), &number))
		trace->resumed = (int)number;
	if (json_integer(ppu_json_obj_get(record, "final"), &number))
		trace->final = (int)number;
	if (json_integer(ppu_json_obj_get(record, "us"), &number))
		trace->us = (int)number;
	PpuJson *stop = ppu_json_obj_get(record, "stop");

	if (stop) {
		const char *stop_text = ppu_json_string(stop, "unknown");

		free(trace->stop);
		trace->stop = ppu_strdup(stop_text);
	}
	(void)error;
	(void)error_size;
	return true;
}

static bool trace_json_step(PpuTrace *trace, PpuJson *record, size_t ordinal, char *error,
			    size_t error_size)
{
	PpuTraceStep step = {0};
	uint64_t number = 0;

	step.index = (int)ordinal;
	if (json_integer(ppu_json_obj_get(record, "step"), &number))
		step.index = (int)number;
	else if (json_integer(ppu_json_obj_get(record, "index"), &number))
		step.index = (int)number;
	if (!json_integer(ppu_json_obj_get(record, "pc"), &number) || number > 16383)
		return trace_fail(error, error_size, "invalid trace PC at step %zu", ordinal);
	step.pc = (int)number;
	if (!json_integer(ppu_json_obj_get(record, "word"), &number) || number >= PPU_WORD_LIMIT)
		return trace_fail(error, error_size, "invalid trace word at step %zu", ordinal);
	step.word = number;
	if (!json_integer(ppu_json_obj_get(record, "next_pc"), &number) || number > 16383)
		return trace_fail(error, error_size, "invalid next PC at step %zu", ordinal);
	step.next_pc = (int)number;
	if (!trace_context(ppu_json_obj_get(record, "before_ctx"), step.before, step.before_known,
			   error, error_size) &&
	    !trace_context(ppu_json_obj_get(record, "before"), step.before, step.before_known,
			   error, error_size))
		return false;
	if (!trace_context(ppu_json_obj_get(record, "after_ctx"), step.after, step.after_known,
			   error, error_size) &&
	    !trace_context(ppu_json_obj_get(record, "after"), step.after, step.after_known, error,
			   error_size)) {
		memcpy(step.after, step.before, sizeof(step.after));
		memcpy(step.after_known, step.before_known, sizeof(step.after_known));
		PpuJson *changes = ppu_json_obj_get(record, "changes");

		if (changes) {
			if (changes->type != PPU_JSON_ARRAY)
				return trace_fail(error, error_size, "changes must be an array");
			for (size_t index = 0; index < changes->count; index++) {
				PpuJson *change = changes->items[index];
				uint64_t position = 0;
				uint64_t after = 0;

				if (!json_integer(ppu_json_obj_get(change, "index"), &position) ||
				    position >= PPU_TRACE_CONTEXT_WORDS ||
				    !json_integer(ppu_json_obj_get(change, "after"), &after) ||
				    after > UINT32_MAX)
					return trace_fail(error, error_size,
							  "invalid trace change");
				step.after[position] = (uint32_t)after;
				step.after_known[position] = true;
			}
		}
	}
	ppu_trace_add_step(trace, &step);
	return true;
}

static bool parse_json_object(const char *text, const char *source, PpuTrace **output,
			      size_t *output_count, char *error, size_t error_size)
{
	PpuJson *record = ppu_json_parse(text, error, error_size);

	if (!record)
		return false;
	if (record->type != PPU_JSON_OBJECT) {
		ppu_json_free(record);
		return trace_fail(error, error_size, "%s: trace JSON must be an object", source);
	}
	PpuJson *steps = ppu_json_obj_get(record, "steps");

	if (!steps || steps->type != PPU_JSON_ARRAY) {
		ppu_json_free(record);
		return trace_fail(error, error_size, "%s: trace JSON has no steps array", source);
	}
	PpuTrace *trace = ppu_calloc(1, sizeof(*trace));

	trace->source = ppu_strdup(source);
	trace->stop = ppu_strdup("json");
	if (!trace_json_metadata(trace, record, error, error_size))
		goto fail;
	PpuJson *initial = ppu_json_obj_get(record, "initial_context");

	if (!initial)
		initial = ppu_json_obj_get(record, "words");
	if (initial) {
		bool known[PPU_TRACE_CONTEXT_WORDS];

		if (!trace_context(initial, trace->initial, known, error, error_size))
			goto fail;
		trace->has_initial = true;
	}
	for (size_t index = 0; index < steps->count; index++)
		if (!trace_json_step(trace, steps->items[index], index, error, error_size))
			goto fail;
	ppu_json_free(record);
	*output = trace;
	*output_count = 1;
	return true;
fail:
	ppu_trace_free(trace, 1);
	ppu_json_free(record);
	return false;
}

static bool parse_jsonl(const char *text, const char *source, PpuTrace **output,
			size_t *output_count, char *error, size_t error_size)
{
	PpuJson **records = NULL;
	size_t count = 0;
	size_t cap = 0;
	char *copy = ppu_strdup(text);
	char *save = NULL;
	PpuTrace *traces = NULL;
	size_t trace_count = 0;
	bool ok = false;

	for (char *line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		while (isspace((unsigned char)*line))
			line++;
		if (!*line)
			continue;
		PpuJson *record = ppu_json_parse(line, error, error_size);

		if (!record || record->type != PPU_JSON_OBJECT) {
			ppu_json_free(record);
			goto done;
		}
		if (count == cap) {
			cap = cap ? cap * 2 : 64;
			records = ppu_realloc(records, cap * sizeof(*records));
		}
		records[count++] = record;
	}
	if (!count) {
		trace_fail(error, error_size, "%s: empty JSONL trace", source);
		goto done;
	}
	for (size_t index = 0; index < count; index++) {
		PpuJson *record = records[index];
		PpuJson *id_value = ppu_json_obj_get(record, "trace_id");
		const char *id = ppu_json_string(id_value, "default");
		PpuTrace *trace = NULL;

		for (size_t candidate = 0; candidate < trace_count; candidate++)
			if (!strcmp(ppu_json_string(
					    ppu_json_obj_get(records[candidate], "trace_id"),
					    "default"),
				    id)) {
				trace = &traces[candidate];
				break;
			}
		if (!trace) {
			traces = ppu_realloc(traces, (trace_count + 1) * sizeof(*traces));
			memset(&traces[trace_count], 0, sizeof(*traces));
			trace = &traces[trace_count++];
			trace->source = ppu_strdup(source);
			trace->trace_id = ppu_strdup(id);
			trace->stop = ppu_strdup("jsonl");
			if (!trace_json_metadata(trace, record, error, error_size))
				goto done;
			bool known[PPU_TRACE_CONTEXT_WORDS];

			if (!trace_context(ppu_json_obj_get(record, "before_ctx"), trace->initial,
					   known, error, error_size))
				goto done;
			trace->has_initial = true;
		}
		if (!trace_json_step(trace, record, trace->count, error, error_size))
			goto done;
	}
	*output = traces;
	*output_count = trace_count;
	traces = NULL;
	trace_count = 0;
	ok = true;
done:
	for (size_t index = 0; index < count; index++)
		ppu_json_free(records[index]);
	free(records);
	ppu_trace_free(traces, trace_count);
	free(copy);
	return ok;
}

static char *trace_trim(char *text)
{
	while (isspace((unsigned char)*text))
		text++;
	size_t length = strlen(text);

	while (length && isspace((unsigned char)text[length - 1]))
		text[--length] = 0;
	return text;
}

static bool parse_raw_step(const char *line, const PpuTraceStep *previous, PpuTraceStep *step,
			   char *error, size_t error_size)
{
	int offset = 0;
	int index = 0;
	int pc = 0;
	int next_pc = 0;
	uint64_t word = 0;

	if (sscanf(line, "s=%d pc=%d w=%" SCNx64 " next=%d %n", &index, &pc, &word, &next_pc,
		   &offset) != 4)
		return trace_fail(error, error_size, "malformed trace step: %s", line);
	memset(step, 0, sizeof(*step));
	step->index = index;
	step->pc = pc;
	step->next_pc = next_pc;
	step->word = word;
	if (previous) {
		memcpy(step->before, previous->after, sizeof(step->before));
		memcpy(step->before_known, previous->after_known, sizeof(step->before_known));
	}
	memcpy(step->after, step->before, sizeof(step->after));
	memcpy(step->after_known, step->before_known, sizeof(step->after_known));
	const char *cursor = line + offset;

	while (*cursor) {
		int position = 0;
		unsigned int value = 0;
		int consumed = 0;

		if (sscanf(cursor, " c%d=%x%n", &position, &value, &consumed) != 2 || !consumed)
			return trace_fail(error, error_size, "malformed trace change: %s", cursor);
		if (position < 0 || position >= PPU_TRACE_CONTEXT_WORDS)
			return trace_fail(error, error_size, "trace change index out of range");
		step->after[position] = value;
		step->after_known[position] = true;
		cursor += consumed;
	}
	return true;
}

static bool parse_raw(const char *text, const char *source, PpuTrace **output, size_t *output_count,
		      char *error, size_t error_size)
{
	PpuTrace *trace = ppu_calloc(1, sizeof(*trace));
	char *copy = ppu_strdup(text);
	char *save = NULL;
	char *header = NULL;
	char *trailer = NULL;
	char **body = NULL;
	size_t body_count = 0;
	size_t body_cap = 0;
	bool ok = false;

	trace->source = ppu_strdup(source);
	for (char *line = strtok_r(copy, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		line = trace_trim(line);
		if (!strncmp(line, "trace hook=", 11)) {
			header = line;
			continue;
		}
		if (!strncmp(line, "end ", 4)) {
			trailer = line;
			break;
		}
		if (!*line || !strcmp(line, "rc=0"))
			continue;
		if (body_count == body_cap) {
			body_cap = body_cap ? body_cap * 2 : 64;
			body = ppu_realloc(body, body_cap * sizeof(*body));
		}
		body[body_count++] = line;
	}
	if (!trailer) {
		trace_fail(error, error_size, "%s: no trace trailer", source);
		goto done;
	}
	int rc = 0;
	int me = 0;
	int steps = 0;
	int resumed = 0;
	int final = 0;
	int us = 0;
	char stop[32] = {0};

	if (sscanf(trailer, "end rc=%d me=%d steps=%d stop=%31s resumed=%x final=%x us=%d", &rc,
		   &me, &steps, stop, &resumed, &final, &us) != 7) {
		trace_fail(error, error_size, "%s: malformed trace trailer", source);
		goto done;
	}
	trace->rc = rc;
	trace->me = me;
	trace->resumed = resumed;
	trace->final = final;
	trace->us = us;
	trace->stop = ppu_strdup(stop);
	PpuTraceStep previous = {0};
	bool have_previous = false;

	if (header) {
		int hook = 0;
		int entry = 0;
		int dbg = 0;
		int offset = 0;

		if (sscanf(header, "trace hook=%d entry=%d me=%d dbg=%d ctx %n", &hook, &entry, &me,
			   &dbg, &offset) != 4) {
			trace_fail(error, error_size, "%s: malformed trace header", source);
			goto done;
		}
		trace->hook = hook;
		trace->entry = entry;
		trace->dbg = dbg;
		trace->has_hook = true;
		trace->has_entry = true;
		char *cursor = header + offset;

		for (size_t index = 0; index < PPU_TRACE_CONTEXT_WORDS; index++) {
			char *end = NULL;
			unsigned long value = strtoul(cursor, &end, 16);

			if (end == cursor || value > UINT32_MAX) {
				trace_fail(error, error_size, "%s: malformed trace context",
					   source);
				goto done;
			}
			trace->initial[index] = (uint32_t)value;
			cursor = end;
		}
		memcpy(previous.after, trace->initial, sizeof(previous.after));
		memset(previous.after_known, 1, sizeof(previous.after_known));
		have_previous = true;
		trace->has_initial = true;
	}
	for (size_t index = 0; index < body_count; index++) {
		PpuTraceStep step = {0};

		if (!parse_raw_step(body[index], have_previous ? &previous : NULL, &step, error,
				    error_size))
			goto done;
		ppu_trace_add_step(trace, &step);
		previous = step;
		have_previous = true;
	}
	if (steps != (int)trace->count) {
		trace_fail(error, error_size, "%s: trailer step count does not match body", source);
		goto done;
	}
	*output = trace;
	*output_count = 1;
	trace = NULL;
	ok = true;
done:
	ppu_trace_free(trace, 1);
	free(body);
	free(copy);
	return ok;
}

bool ppu_trace_parse(const char *text, const char *source, const char *format, PpuTrace **output,
		     size_t *output_count, char *error, size_t error_size)
{
	*output = NULL;
	*output_count = 0;
	const char *selected = format ? format : "auto";
	const char *first = text;

	while (*first && isspace((unsigned char)*first))
		first++;
	if (!strcmp(selected, "auto"))
		selected = *first == '{' ? "json" : "raw";
	if (!strcmp(selected, "raw"))
		return parse_raw(text, source, output, output_count, error, error_size);
	if (!strcmp(selected, "jsonl"))
		return parse_jsonl(text, source, output, output_count, error, error_size);
	if (!strcmp(selected, "json")) {
		if (parse_json_object(text, source, output, output_count, error, error_size))
			return true;
		return parse_jsonl(text, source, output, output_count, error, error_size);
	}
	return trace_fail(error, error_size, "unknown trace format '%s'", selected);
}

char *ppu_trace_read_file(const char *path, char *error, size_t error_size)
{
	size_t length = strlen(path);

	if (length >= 3 && !strcmp(path + length - 3, ".gz")) {
		PpuBuffer command;

		ppu_buf_init(&command);
		ppu_buf_printf(&command, "gzip -dc -- '");
		for (const char *cursor = path; *cursor; cursor++) {
			if (*cursor == '\'')
				ppu_buf_puts(&command, "'\\''");
			else
				ppu_buf_putc(&command, *cursor);
		}
		ppu_buf_putc(&command, '\'');
		FILE *stream = popen(command.data, "r");

		free(command.data);
		if (!stream) {
			trace_fail(error, error_size, "cannot run gzip");
			return NULL;
		}
		PpuBuffer data;
		ppu_buf_init(&data);
		char buffer[4096];
		size_t received = 0;

		while ((received = fread(buffer, 1, sizeof(buffer), stream)))
			ppu_buf_append(&data, buffer, received);
		int status = pclose(stream);

		if (status) {
			ppu_buf_free(&data);
			trace_fail(error, error_size, "gzip failed");
			return NULL;
		}
		return ppu_buf_take(&data);
	}
	size_t size = 0;
	char *text = ppu_read_file(path, &size);

	if (!text)
		trace_fail(error, error_size, "%s", strerror(errno));
	return text;
}
