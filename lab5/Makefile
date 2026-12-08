CC = gcc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror -pedantic

BUILD_DIR := build
BINARY_LIB := $(BUILD_DIR)/liblab5_binary.so
TERNARY_LIB := $(BUILD_DIR)/liblab5_ternary.so
RUNPATH := -Wl,-rpath,'$$ORIGIN'

.PHONY: all clean report trace
all: $(BINARY_LIB) $(TERNARY_LIB) $(BUILD_DIR)/program1 $(BUILD_DIR)/program2

$(BUILD_DIR):
	mkdir -p $@

$(BINARY_LIB): src/binary_bubble.c src/contracts.h src/format_number.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC -shared $(LDFLAGS) -Wl,-soname,$(@F) -o $@ $< $(LDLIBS)

$(TERNARY_LIB): src/ternary_quick.c src/contracts.h src/format_number.h | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -fPIC -shared $(LDFLAGS) -Wl,-soname,$(@F) -o $@ $< $(LDLIBS)

$(BUILD_DIR)/program1: src/program1.c src/cli.c src/cli.h src/contracts.h $(BINARY_LIB) | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ src/program1.c src/cli.c -L$(BUILD_DIR) -llab5_binary $(RUNPATH) $(LDLIBS)

$(BUILD_DIR)/program2: src/program2.c src/cli.c src/cli.h src/contracts.h | $(BINARY_LIB) $(TERNARY_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ src/program2.c src/cli.c $(RUNPATH) -ldl $(LDLIBS)

clean:
	rm -rf $(BUILD_DIR)

report:
	$(MAKE) -C report

trace: $(BUILD_DIR)/program2
	@set -eu; \
	work=$$(mktemp -d report/.trace.XXXXXX); \
	trap 'rm -rf "$$work"' EXIT; \
	printf '%s\n' '1 10' 0 '1 10' 0 '1 10' | \
	    strace -yy -s 160 -o "$$work/strace.txt" "$(BUILD_DIR)/program2"; \
	grep -E -e 'execve\(|munmap\(|write\(1[<,]|\+\+\+ exited' \
	    -e 'openat\(.*liblab5_(binary|ternary)\.so.* = [0-9]' \
	    -e 'mmap\(.*liblab5_(binary|ternary)\.so' "$$work/strace.txt" \
	    > "$$work/strace_short.txt"; \
	mv "$$work/strace.txt" "$$work/strace_short.txt" report/
