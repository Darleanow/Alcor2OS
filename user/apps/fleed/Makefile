include ../../common.mk

NC_ROOT   := $(USER_BASE)/../thirdparty/ncurses-install/usr
NC_A      := $(NC_ROOT)/lib/libncursesw.a $(NC_ROOT)/lib/libtinfow.a
NCURSES_SUB := $(wildcard $(NC_ROOT)/include/ncurses)
NC_CFLAGS := -I$(NC_ROOT)/include $(if $(NCURSES_SUB),-I$(NC_ROOT)/include/ncurses)

ifneq ($(filter-out test test-unit test-ui clean,$(or $(MAKECMDGOALS),all)),)
ifeq ($(strip $(CXX)),)
$(error Need thirdparty/musl-cross/bin/x86_64-linux-musl-g++)
endif

ifneq ($(words $(wildcard $(NC_A))),$(words $(NC_A)))
$(error fleed requires ncurses. Run "make ncurses" from the repository root.)
endif
endif

APP     := fleed
OUT_DIR := $(BUILD_DIR)/apps/$(APP)
SRCS    := $(wildcard src/*.cpp)
OBJS    := $(SRCS:%.cpp=$(OUT_DIR)/%.o)
TARGET  := $(BUILD_DIR)/apps/$(APP).elf

GR_A    := $(BUILD_DIR)/lib/libgrendizer.a
SPZ_A   := $(BUILD_DIR)/lib/libspazer.a

.PHONY: all clean

all: $(TARGET)

$(OUT_DIR):
	@mkdir -p $(OUT_DIR)

$(OUT_DIR)/%.o: %.cpp | $(OUT_DIR)
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -MMD -MP -Iinclude $(NC_CFLAGS) -D_XOPEN_SOURCE_EXTENDED -c $< -o $@

$(TARGET): $(OBJS) $(CRT0) $(GR_A) $(SPZ_A) $(NC_A)
	$(CXX) -nostdlib -static -T $(USER_LD) $(CRT0) $(OBJS) \
	  $(GR_A) $(SPZ_A) $(NC_A) $(MUSL_LIB)/libc.a $(CXX_SHLIBS) -o $@
	@echo "Built $@"

-include $(OBJS:.o=.d)

clean:
	rm -rf $(OUT_DIR) $(TARGET)

# Host tests use the system ncurses headers and never link guest objects.
HOST_CC  ?= cc
HOST_CXX ?= c++
HOST_DIR := $(OUT_DIR)/host
HOST_FLAGS := -Iinclude -I$(USER_BASE)/include -D_XOPEN_SOURCE_EXTENDED
HOST_CXXFLAGS := -std=c++17 -Wall -Wextra $(HOST_FLAGS)
HOST_LIBS := grendizer.c $(addprefix spazer/,bar.c init.c input.c pad.c widgets.c)
HOST_OBJS := $(HOST_LIBS:%.c=$(HOST_DIR)/%.o)

.PHONY: test test-unit test-ui
test: test-unit test-ui

test-unit: | $(OUT_DIR)
	$(HOST_CXX) $(HOST_CXXFLAGS) tests/fleed.cpp src/Buffer.cpp src/Input.cpp -o $(OUT_DIR)/test-fleed
	@set -e; file=$$(mktemp); trap 'rm -f "$$file"' EXIT; $(OUT_DIR)/test-fleed "$$file"

$(HOST_DIR)/%.o: $(USER_BASE)/lib/%.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_FLAGS) -MMD -MP -c $< -o $@

-include $(HOST_OBJS:.o=.d)

test-ui: $(HOST_OBJS)
	$(HOST_CXX) $(HOST_CXXFLAGS) $(SRCS) $^ -lncursesw -o $(HOST_DIR)/fleed
	$(HOST_CXX) $(HOST_CXXFLAGS) tests/session.cpp -o $(HOST_DIR)/test-session
	$(HOST_DIR)/test-session $(HOST_DIR)/fleed
