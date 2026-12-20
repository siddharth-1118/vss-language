# Makefile for Very Simple Syntax (VSS) Programming Language
# Supports GCC / Clang on Windows (MinGW / MSYS2), Linux, and macOS.
#
# Build configurations:
#   make BUILD=release                       # VM + Systems + Cranelift (default)
#   make BUILD=debug                         # Debug symbols (-g -O0)
#   make ENABLE_CRANELIFT=0                  # VM + Systems (no Rust/Cranelift)
#   make ENABLE_SYSTEMS=0 ENABLE_CRANELIFT=0 # VM-only
#   make wasm                                # WASM Explorer (explorer/vss_explorer.{js,wasm})

CC ?= gcc
CARGO ?= cargo
AR ?= ar
TARGET = vss

VERSION ?= 3.4.0-phase17-rc2
BUILD ?= release
ENABLE_SYSTEMS ?= 1
ENABLE_CRANELIFT ?= 1
ENABLE_DURABLE_TEST_HOOKS ?= 0
USE_SYSTEM_SQLITE ?= 0

ifeq ($(BUILD),debug)
    OPT_CFLAGS ?= -O0 -g
    BUILD_TYPE = Debug
else
    OPT_CFLAGS ?= -O2
    BUILD_TYPE = Release
endif

CFLAGS ?= -std=c99 $(OPT_CFLAGS) -Wall -Wextra
ALL_CPPFLAGS = -Iinclude -DVSS_VERSION_STRING=\"$(VERSION)\" -DVSS_BUILD_TYPE=\"$(BUILD_TYPE)\" $(CPPFLAGS)

ifeq ($(ENABLE_SYSTEMS),0)
    ALL_CPPFLAGS += -DVSS_NO_SYSTEMS -DVSS_NO_CRANELIFT
    ENABLE_CRANELIFT = 0
else ifeq ($(ENABLE_CRANELIFT),0)
    ALL_CPPFLAGS += -DVSS_NO_CRANELIFT
endif

ifeq ($(ENABLE_DURABLE_TEST_HOOKS),1)
    ALL_CPPFLAGS += -DVSS_DURABLE_TEST_HOOKS
endif

ifeq ($(USE_SYSTEM_SQLITE),0)
    ALL_CPPFLAGS += -DVSS_SQLITE_STATIC
    SQLITE_SRCS = third_party/sqlite3/sqlite3.c
else
    SQLITE_SRCS =
endif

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
ifdef CARGO_TARGET
    CRANELIFT_LIB = cranelift_bridge/target/$(CARGO_TARGET)/release/vss_cranelift_bridge.lib
    CARGO_TARGET_FLAG = --target $(CARGO_TARGET)
else
    CRANELIFT_LIB = cranelift_bridge/target/release/vss_cranelift_bridge.lib
    CARGO_TARGET_FLAG =
endif
    CRANELIFT_SYS_LIBS = -luserenv -lntdll -lbcrypt -ladvapi32 -lws2_32
ifdef MSYSTEM
    RM = rm -f
    MKDIR_WASM = mkdir -p "$(WASM_OUT_DIR)"
else
    RM = del /f /q
    MKDIR_WASM = if not exist "$(subst /,\,$(WASM_OUT_DIR))" mkdir "$(subst /,\,$(WASM_OUT_DIR))"
endif
else
    UNAME_S := $(shell uname -s)
    LDFLAGS += -lm -lpthread -ldl
    RM = rm -f
    MKDIR_WASM = mkdir -p "$(WASM_OUT_DIR)"
ifdef CARGO_TARGET
    CRANELIFT_LIB = cranelift_bridge/target/$(CARGO_TARGET)/release/libvss_cranelift_bridge.a
    CARGO_TARGET_FLAG = --target $(CARGO_TARGET)
else
    CRANELIFT_LIB = cranelift_bridge/target/release/libvss_cranelift_bridge.a
    CARGO_TARGET_FLAG =
endif
ifeq ($(UNAME_S),Darwin)
    CRANELIFT_SYS_LIBS = -framework Security -framework CoreFoundation -liconv
else
    CRANELIFT_SYS_LIBS = -ldl -lpthread -lm
endif
endif

# Shared core VM/bytecode modules (also used by WASM Explorer)
CORE_VM_SRCS = src/ast.c \
               src/argon2id.c \
               src/builtins.c \
               src/chunk.c \
               src/compiler.c \
               src/env.c \
               src/explorer.c \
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
               src/vss_regex.c

SYSTEMS_FE_SRCS = src/systems/type.c \
                  src/systems/type_diag.c \
                  src/systems/type_env.c \
                  src/systems/type_check.c \
                  src/systems/mir.c \
                  src/systems/mir_cfg.c \
                  src/systems/mir_builder.c \
                  src/systems/ownership.c \
                  src/systems/borrow_diag.c \
                  src/systems/borrow.c

SYSTEMS_BE_SRCS = src/systems/layout.c \
                  src/systems/backend.c

SRCS = $(CORE_VM_SRCS) src/cli.c src/interpreter.c src/main.c src/prism_native.c \
       src/run_store.c src/checkpoint.c src/durable_serde.c src/artifact.c src/durable.c src/recovery.c $(SQLITE_SRCS)

ifeq ($(ENABLE_SYSTEMS),1)
    SRCS += $(SYSTEMS_FE_SRCS)
ifeq ($(ENABLE_CRANELIFT),1)
    SRCS += $(SYSTEMS_BE_SRCS)
    EXTRA_DEPS += $(CRANELIFT_LIB)
    EXTRA_LIBS += $(CRANELIFT_LIB) $(CRANELIFT_SYS_LIBS)
endif
endif

OBJS = $(SRCS:.c=.o)
RT_LIB = runtime/libvss_native_rt.a
RT_OBJ = runtime/vss_native_rt.o

.PHONY: all clean clean-wasm pqc-lib test install wasm sync-packages

HDRS = $(wildcard include/*.h) $(wildcard include/systems/*.h)
CRANELIFT_SRCS = cranelift_bridge/Cargo.toml cranelift_bridge/Cargo.lock cranelift_bridge/src/lib.rs

all: $(TARGET) $(RT_LIB)

$(CRANELIFT_LIB): $(CRANELIFT_SRCS)
	$(CARGO) build --release --locked $(CARGO_TARGET_FLAG) --manifest-path cranelift_bridge/Cargo.toml

pqc-lib: src/pqc.c include/pqc.h
	$(CC) -shared -fPIC $(CFLAGS) -DVSS_PQC_SHARED -Iinclude src/pqc.c -o libvss_pqc.so

$(TARGET): $(OBJS) $(EXTRA_DEPS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(EXTRA_LIBS) $(LDFLAGS)

$(RT_OBJ): runtime/vss_native_rt.c
	$(CC) $(ALL_CPPFLAGS) $(CFLAGS) -c $< -o $@

$(RT_LIB): $(RT_OBJ)
	$(AR) rcs $@ $<

# Build only the bytecode pipeline + explorer JSON module for the browser
wasm: $(WASM_TARGET)

$(WASM_TARGET): $(CORE_VM_SRCS)
	$(MKDIR_WASM)
	$(EMCC) $(WASM_CFLAGS) $(CORE_VM_SRCS) -o $(WASM_TARGET) $(WASM_LDFLAGS)

third_party/sqlite3/sqlite3.o: third_party/sqlite3/sqlite3.c
	$(CC) $(ALL_CPPFLAGS) $(OPT_CFLAGS) -w -c $< -o $@

%.o: %.c $(HDRS)
	$(CC) $(ALL_CPPFLAGS) $(CFLAGS) -c $< -o $@

sync-packages:
	mkdir -p packages
	cp -f ../packages/*.vss packages/

clean:
	-$(RM) src/*.o src/*.obj src/systems/*.o src/systems/*.obj third_party/sqlite3/*.o third_party/sqlite3/*.obj $(RT_OBJ) $(RT_LIB) $(TARGET) 2>/dev/null || true

clean-wasm:
	-$(RM) $(WASM_OUT_DIR)/vss_explorer.js $(WASM_OUT_DIR)/vss_explorer.wasm 2>/dev/null || true

test: $(TARGET)
	./$(TARGET) test

install: $(TARGET) sync-packages
ifeq ($(OS),Windows_NT)
	@echo "Installing VSS executable..."
	copy /Y $(TARGET) "C:\Program Files (x86)\VSS\vss.exe"
else
	install -d /usr/local/bin
	install -m 755 $(TARGET) /usr/local/bin/$(TARGET)
endif
