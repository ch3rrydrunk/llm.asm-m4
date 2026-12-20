CROSS ?= aarch64-elf-
A = aarch64
B = $(A)/baremetal
OUT = build
ENGINE = syscalls math matmul threads tokenizer pretok transformer loader gguf arch jgram main
PLATFORM = $(wildcard $(B)/platform/*.s)
SOURCES = $(PLATFORM) $(B)/engine/linux_abi.s $(B)/engine/asmllm.s $(addprefix $(A)/,$(addsuffix .s,$(ENGINE)))
OBJECTS = $(addprefix $(OUT)/,$(SOURCES:.s=.o))
EFI = $(OUT)/BOOTAA64.EFI

.PHONY: all run smoke
all: $(EFI)

$(OUT)/$(A)/transformer.o: FLAGS = --defsym BM_KV=1
$(OUT)/$(A)/matmul.o: FLAGS = --defsym A64_EXACT=0 --defsym Q8_RTSEL=1
$(OUT)/%.o: %.s $(wildcard $(A)/*.inc $(B)/platform/*.inc) Makefile
	@mkdir -p $(@D)
	@$(CROSS)as -march=armv8.2-a+lse+dotprod -I$(B)/platform -I$(A) $(FLAGS) $< -o $@

$(OUT)/image.elf: $(OBJECTS) $(B)/platform/link.ld
	$(CROSS)ld -pie --no-dynamic-linker -z text -z norelro -z noexecstack -T $(B)/platform/link.ld $(OBJECTS) -o $@

$(EFI): $(OUT)/image.elf
	$(CROSS)objcopy -O binary $< $@
	python3 -c 'import os; os.truncate("$@", (os.path.getsize("$@") + 4095) & ~4095)'

$(OUT)/metal-head: metal/bridge.m
	@mkdir -p $(@D)
	clang -O3 -fobjc-arc -Wall -framework Foundation -framework Metal $< -o $@

run smoke: $(EFI)
	python3 m4.py $@ $(ARGS)
