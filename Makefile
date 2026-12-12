# SPDX-License-Identifier: MIT
CC ?= cc
CPPFLAGS += -Iinclude -Isrc
CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Werror
LDFLAGS ?=
LDLIBS ?=
SOURCES = src/main.c src/util.c src/json.c src/isa.c src/isa_explain.c src/isa_format.c src/assembler.c src/asm_parse.c src/asm_encode.c src/cc.c src/cc_common.c src/cc_lexer.c src/cc_parser.c src/cc_semantic.c src/cc_codegen.c src/liveness.c src/pack.c src/trace.c src/trace_view.c src/sim.c src/test.c src/sdk_parse.c src/sdk_batch.c src/sdk.c src/sdk_output.c src/sdk_ops.c src/sdk_cli.c src/conformance.c src/board.c src/board_serial.c src/board_tftp.c
OBJS = $(SOURCES:.c=.o)
DATA = conformance-cases.json lab-abi2.json context-map.json hook-registers.json hook-registers-empirical.json hw-semantics.json metadata-map.json annotations.json

.PHONY: all clean test install format check-format fuzz
all: ppu
ppu: $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)
%.o: %.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<
test: ppu tests/test_core tests/diff/ppuc_cases tests/diff/sdk_cases tests/conformance_sim
	./tests/run.sh
install: ppu
	install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/share/ppu
	install -m 0755 ppu $(DESTDIR)$(PREFIX)/bin/ppu
	for f in $(DATA); do cp -L data/$$f $(DESTDIR)$(PREFIX)/share/ppu/$$f; done
tests/test_core: tests/test_core.c $(filter-out src/main.o,$(OBJS))
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/test_core.c $(filter-out src/main.o,$(OBJS)) $(LDLIBS)
tests/diff/sdk_cases: tests/diff/sdk_cases.c $(filter-out src/main.o,$(OBJS))
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/diff/sdk_cases.c $(filter-out src/main.o,$(OBJS)) $(LDLIBS)
tests/diff/ppuc_cases: tests/diff/ppuc_cases.c $(filter-out src/main.o,$(OBJS))
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/diff/ppuc_cases.c $(filter-out src/main.o,$(OBJS)) $(LDLIBS)
tests/conformance_sim: tests/conformance_sim.c $(filter-out src/main.o,$(OBJS))
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/conformance_sim.c $(filter-out src/main.o,$(OBJS)) $(LDLIBS)
FUZZ_CC ?= clang
FUZZ_CFLAGS = -std=c11 -Wall -Wextra -Werror -g -O1 -fno-omit-frame-pointer \
	-fsanitize=fuzzer,address,undefined
FUZZ_SOURCES = $(filter-out src/main.c,$(SOURCES))
FUZZ_TARGETS = tests/fuzz/fuzz_asm tests/fuzz/fuzz_ppuc tests/fuzz/fuzz_json \
	tests/fuzz/fuzz_pack tests/fuzz/fuzz_trace
fuzz: $(FUZZ_TARGETS)
tests/fuzz/fuzz_%: tests/fuzz/fuzz_%.c $(FUZZ_SOURCES)
	$(FUZZ_CC) $(CPPFLAGS) $(FUZZ_CFLAGS) -o $@ $< $(FUZZ_SOURCES)
CLANG_FORMAT ?= $(shell if [ -x /opt/homebrew/opt/llvm/bin/clang-format ]; then echo /opt/homebrew/opt/llvm/bin/clang-format; else command -v clang-format; fi)
format:
	find src include tests -type f \( -name '*.c' -o -name '*.h' \) -print0 | xargs -0 $(CLANG_FORMAT) -i
check-format:
	@failed=0; for f in $$(find src include tests -type f \( -name '*.c' -o -name '*.h' \) | sort); do $(CLANG_FORMAT) --dry-run --Werror $$f || failed=1; done; exit $$failed
clean:
	rm -f ppu $(OBJS) tests/test_core tests/diff/ppuc_cases tests/diff/sdk_cases tests/conformance_sim \
		$(FUZZ_TARGETS)
	rm -rf *.dSYM tests/*.dSYM tests/diff/*.dSYM tests/fuzz/*.dSYM
