# Makefile for Very Simple Syntax (VSS) Programming Language
# Supports GCC / Clang on Windows (MinGW / MSYS2), Linux, and macOS.

CC ?= gcc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra
TARGET = vss

VERSION ?= dev
BUILD_TYPE ?= Debug
ALL_CPPFLAGS = -Iinclude -DVSS_VERSION_STRING=\"$(VERSION)\" -DVSS_BUILD_TYPE=\"$(BUILD_TYPE)\" $(CPPFLAGS)

EMCC ?= emcc
WASM_OUT_DIR ?= ../explorer
WASM_TARGET = $(WASM_OUT_DIR)/vss_explorer.js
WASM_CFLAGS = -std=c99 -O2 -Wall -Wextra -DVSS_EXPLORER_WASM -Iinclude
WASM_LDFLAGS = -lm \
               -sEXPORTED_FUNCTIONS=_vss_explore_source_json \
               -sEXPORTED_RUNTIME_METHODS=ccall,cwrap \
               -sALLOW_MEMORY_GROWTH=1 \
               -sMODULARIZE=1 \
               -sEXPORT_NAME=createVssExplorer \
               -sENVIRONMENT=web \
               -sNO_EXIT_RUNTIME=1

ifeq ($(OS),Windows_NT)
    TARGET := vss.exe
    LDFLAGS += -lws2_32 -lshell32
ifdef MSYSTEM
    RM = rm -f
    MKDIR_WASM = mkdir -p "$(WASM_OUT_DIR)"
else
    RM = del /f /q
    MKDIR_WASM = if not exist "$(subst /,\,$(WASM_OUT_DIR))" mkdir "$(subst /,\,$(WASM_OUT_DIR))"
endif
else
    UNAME_S := $(shell uname -s)
    LDFLAGS += -lm -lpthread
    RM = rm -f
    MKDIR_WASM = mkdir -p "$(WASM_OUT_DIR)"
endif

# Shared core modules used by both the native CLI and the WebAssembly explorer
CORE_SRCS = src/ast.c \
            src/argon2id.c \
            src/builtins.c \
            src/chunk.c \
            src/compiler.c \
            src/env.c \
            src/explorer.c \
            src/http_client.c \
            src/json.c \
            src/lexer.c \
            src/object.c \
            src/parser.c \
            src/platform.c \
            src/pqc.c \
            src/pqc_mldsa.c \
            src/pqc_slhdsa.c \
            src/semantic.c \
            src/token.c \
            src/value.c \
            src/vm.c \
            src/vss_regex.c \
            src/systems/type.c \
            src/systems/type_diag.c \
            src/systems/type_env.c \
            src/systems/type_check.c \
            src/systems/mir.c \
            src/systems/mir_cfg.c \
            src/systems/mir_builder.c \
            src/systems/ownership.c \
            src/systems/borrow_diag.c \
            src/systems/borrow.c

# Native CLI additionally compiles cli.c, main.c, and legacy interpreter.c.
# (Removed missing src/vss_concurrency.c; nothing in src/ or include/ references it.)
SRCS = $(CORE_SRCS) \
       src/cli.c \
       src/interpreter.c \
       src/main.c

OBJS = $(SRCS:.c=.o)

.PHONY: all clean clean-wasm pqc-lib test install wasm

HDRS = $(wildcard include/*.h)

all: $(TARGET)

pqc-lib: src/pqc.c include/pqc.h
	$(CC) -shared -fPIC $(CFLAGS) -DVSS_PQC_SHARED -Iinclude src/pqc.c -o libvss_pqc.so

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

# Build only the bytecode pipeline + explorer JSON module for the browser (no CLI/interpreter.c)
wasm: $(WASM_TARGET)

$(WASM_TARGET): $(CORE_SRCS)
	$(MKDIR_WASM)
	$(EMCC) $(WASM_CFLAGS) $(CORE_SRCS) -o $(WASM_TARGET) $(WASM_LDFLAGS)

%.o: %.c $(HDRS)
	$(CC) $(ALL_CPPFLAGS) $(CFLAGS) -c $< -o $@

clean:
	-$(RM) src/*.o src/*.obj src/systems/*.o src/systems/*.obj $(TARGET) 2>/dev/null || true

clean-wasm:
	-$(RM) $(WASM_OUT_DIR)/vss_explorer.js $(WASM_OUT_DIR)/vss_explorer.wasm 2>/dev/null || true

test: $(TARGET)
	./$(TARGET) test

install: $(TARGET)
ifeq ($(OS),Windows_NT)
	@echo "Installing VSS executable..."
	copy /Y $(TARGET) "C:\Program Files (x86)\VSS\vss.exe"
else
	install -d /usr/local/bin
	install -m 755 $(TARGET) /usr/local/bin/$(TARGET)
endif
