BUILD_DIR := build
SOURCE_DIR := .
ELF := $(BUILD_DIR)/interop.elf
ROM := interop.z64
ODIN ?= ../../../odin
SDK_VALIDATOR := ../validate_sdk.py
LINKER_SCRIPT := ../../n64_embedder/n64_embedder.ld

all: $(ROM)

ifneq ($(MAKECMDGOALS),clean)
ifndef N64_INST
$(error N64_INST must point to the installed libdragon toolchain)
endif
include $(N64_INST)/include/n64.mk
endif

validate-sdk:
	python3 $(SDK_VALIDATOR) "$(N64_INST)"

$(ELF): $(BUILD_DIR)/start.o $(BUILD_DIR)/interop.o $(BUILD_DIR)/odin_side.o
	$(N64_LD) -T $(LINKER_SCRIPT) -Map=$(BUILD_DIR)/interop.map -o $@ $^

$(BUILD_DIR)/start.o $(BUILD_DIR)/interop.o $(BUILD_DIR)/odin_side.o: | validate-sdk

$(ROM): N64_ROM_TITLE = "Odin O64 ABI"

$(BUILD_DIR)/odin_side.o: interop.odin $(ODIN)
	@mkdir -p $(dir $@)
	$(ODIN) build $< -file -target:freestanding_mips32be -build-mode:obj \
		-o:speed -no-entry-point -no-thread-local -default-to-nil-allocator \
		-reloc-mode:static -out:$@

check: CC = $(N64_CC)
check: CXX = $(N64_CXX)
check: CFLAGS += $(N64_CFLAGS)
check: CXXFLAGS += $(N64_CXXFLAGS)
check: ASFLAGS += $(N64_ASFLAGS)
check: $(ELF)
	python3 run.py $(ELF)

clean:
	rm -rf $(BUILD_DIR) *.z64

.PHONY: all check clean validate-sdk
