CROSS_COMPILE ?= /usr/local/arm/gcc-arm-9.2-2019.12-x86_64-arm-none-linux-gnueabihf/bin/arm-none-linux-gnueabihf-
CC := $(CROSS_COMPILE)gcc

LVGL_DIR := lvgl
BUILD_DIR := build
TARGET := battui

CFLAGS := -O2 -Wall -Wextra -Wshadow -std=gnu99 -MMD -MP \
          -DLV_CONF_INCLUDE_SIMPLE \
          -I. -I$(LVGL_DIR) -Isrc

LDFLAGS := -lm -lpthread

# Collect LVGL C sources (exclude examples/demos/tests)
LVGL_SRCS := $(shell find $(LVGL_DIR)/src -name "*.c")
APP_SRCS  := $(wildcard src/*.c)

SRCS := $(APP_SRCS) $(LVGL_SRCS)
OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

.PHONY: all clean fetch-lvgl

all: $(TARGET)

-include $(DEPS)

$(TARGET): $(OBJS)
	$(CC) -o $@ $^ $(LDFLAGS)
	@echo "Built $@ successfully -> $$($(CROSS_COMPILE)size $@ | tail -n 1)"

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

fetch-lvgl:
	@if [ ! -d "$(LVGL_DIR)" ]; then \
		git clone --depth 1 --branch v9.2.2 https://github.com/lvgl/lvgl.git $(LVGL_DIR); \
	fi

clean:
	rm -rf $(BUILD_DIR) $(TARGET)
