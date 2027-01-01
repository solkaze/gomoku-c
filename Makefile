# 五目並べAI Makefile
# -----------------------------------
# Targets:
#   make / make release : Build optimized binary
#   make debug          : Build debug binary
#   make run            : Build and run
#   make test           : Build and run tests
#   make clean          : Remove build artifacts
#

# --- Project settings ---
APP_NAME     := gomoku
SRC_DIR      := src
INC_DIR      := include
BUILD_DIR    := build
BIN_DIR      := bin
DATA_DIR     := data

CC           ?= gcc
PKG_CONFIG   ?= pkg-config
RM           := rm -rf
CP           := cp -a
MKDIR_P      := mkdir -p

C_STD        := -std=c17
WARNINGS     := -Wall -Wextra

# ビルドするマシンのSIMD命令(AVX2など)を使う。別のマシンに配布する場合は make ARCH_FLAGS= で無効化
ARCH_FLAGS   ?= -march=native

COMMON_FLAGS := $(C_STD) $(WARNINGS) $(ARCH_FLAGS) -pthread -MMD -MP
INCLUDES     := -I$(INC_DIR)

CURSES_CFLAGS :=
CURSES_LIBS   :=



OPT_FLAGS_RELEASE := -O3 -g3
OPT_FLAGS_DEBUG   := -O0 -g3

CFLAGS_RELEASE := $(COMMON_FLAGS) $(OPT_FLAGS_RELEASE) $(INCLUDES) $(CURSES_CFLAGS)
CFLAGS_DEBUG   := $(COMMON_FLAGS) $(OPT_FLAGS_DEBUG)   $(INCLUDES) $(CURSES_CFLAGS)
LDFLAGS_COMMON   := -pthread $(CURSES_LIBS)


SRCS := \
  $(SRC_DIR)/.libgomoku.c \
  $(SRC_DIR)/alpha_beta.c \
  $(SRC_DIR)/bit_board.c \
  $(SRC_DIR)/csv_data.c \
  $(SRC_DIR)/evaluate.c \
  $(SRC_DIR)/four_win.c \
  $(SRC_DIR)/gomoku_ai.c \
  $(SRC_DIR)/gomoku.c \
  $(SRC_DIR)/prohibit.c \
  $(SRC_DIR)/threat_win.c \
  $(SRC_DIR)/zobrist_hash.c

# Object & dep files live under build/ mirroring src/ tree
OBJS_RELEASE := $(patsubst $(SRC_DIR)/%.c,$(BUILD_DIR)/release/%.o,$(SRCS))
DEPS_RELEASE := $(OBJS_RELEASE:.o=.d)

OBJS_DEBUG   := $(patsubst $(SRC_DIR)/%.c,$(BUILD_DIR)/debug/%.o,$(SRCS))
DEPS_DEBUG   := $(OBJS_DEBUG:.o=.d)

BIN_RELEASE  := $(BIN_DIR)/$(APP_NAME)
BIN_DEBUG    := $(BIN_DIR)/$(APP_NAME)_debug

# --- Default target ---
.PHONY: all
all: release

# --- Release build ---
.PHONY: release
release: $(BIN_RELEASE) post_build_copy

$(BIN_RELEASE): $(OBJS_RELEASE) | $(BIN_DIR)
	$(CC) $(OBJS_RELEASE) -o $@ $(LDFLAGS_COMMON)

# --- Debug build ---
.PHONY: debug
debug: $(BIN_DEBUG) post_build_copy

$(BIN_DEBUG): $(OBJS_DEBUG) | $(BIN_DIR)
	$(CC) $(OBJS_DEBUG) -o $@ $(LDFLAGS_COMMON)

# --- Pattern rules for object compilation ---
# Release objects
$(BUILD_DIR)/release/%.o: $(SRC_DIR)/%.c | $(BUILD_DIR)/release
	@$(MKDIR_P) $(dir $@)
	$(CC) $(CFLAGS_RELEASE) -c $< -o $@

# Debug objects
$(BUILD_DIR)/debug/%.o: $(SRC_DIR)/%.c | $(BUILD_DIR)/debug
	@$(MKDIR_P) $(dir $@)
	$(CC) $(CFLAGS_DEBUG) -c $< -o $@

# --- Post build: copy data directory next to binary ---
.PHONY: post_build_copy
post_build_copy:
	@# Copy data/ to bin/data if it exists
	@if [ -d "$(DATA_DIR)" ]; then \
		$(MKDIR_P) $(BIN_DIR); \
		$(RM) "$(BIN_DIR)/data"; \
		$(CP) "$(DATA_DIR)" "$(BIN_DIR)/"; \
		echo "Copied $(DATA_DIR) -> $(BIN_DIR)/data"; \
	else \
		echo "No $(DATA_DIR) directory to copy (skipped)."; \
	fi

# --- Convenience run target (release by default) ---
.PHONY: run
run: release
	"$(BIN_RELEASE)"

# --- Tests: 本体のオブジェクトをそのままリンクして検証する ---
TEST_BIN  := $(BUILD_DIR)/release/test_ai
TEST_OBJS := $(filter-out %/gomoku.o,$(OBJS_RELEASE))

.PHONY: test
test: $(TEST_BIN)
	"$(TEST_BIN)"

$(TEST_BIN): test/test_ai.c $(TEST_OBJS)
	$(CC) $(CFLAGS_RELEASE) -MF $@.d -MT $@ $< $(TEST_OBJS) -o $@ $(LDFLAGS_COMMON)

# --- Create directories ---
$(BIN_DIR):
	@$(MKDIR_P) $(BIN_DIR)

$(BUILD_DIR)/release:
	@$(MKDIR_P) $(BUILD_DIR)/release

$(BUILD_DIR)/debug:
	@$(MKDIR_P) $(BUILD_DIR)/debug

# --- Cleaning ---
.PHONY: clean
clean:
	$(RM) "$(BUILD_DIR)" "$(BIN_DIR)"

# --- Include auto-generated dependencies (if they exist) ---
-include $(DEPS_RELEASE)
-include $(DEPS_DEBUG)
-include $(TEST_BIN).d
