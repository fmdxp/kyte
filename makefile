# I hate makefiles, I utterly and truly hate them with my life.
# -dany

OUTPUT = kyte.elf
ISO = kyte.iso
TARGET_ARCH = x86_64


BUILD = build
OBJDIR = $(BUILD)/obj
BINDIR = $(BUILD)/bin
ISO_ROOT = $(BUILD)/iso_root
ARCH_DIR = src/arch/$(TARGET_ARCH)

LIMINE_DIR = limine-binary
LIMINE_ARCHIVE = limine-binary.tar.gz

CXX = x86_64-elf-g++
LD  = x86_64-elf-ld
ASM = nasm

CXXFLAGS = -g -O2 -pipe -Wall -Wextra \
	-std=c++23 \
	-ffreestanding \
	-fno-stack-protector \
	-fno-stack-check \
	-fno-lto \
	-fno-PIC \
	-ffunction-sections \
	-fdata-sections \
	-m64 \
	-march=x86-64 \
	-mabi=sysv \
	-mno-80387 \
	-mno-mmx \
	-mno-sse \
	-mno-sse2 \
	-mno-red-zone \
	-mcmodel=kernel \
	-fno-exceptions \
	-fno-rtti

CPPFLAGS = -I $(ARCH_DIR)/includes -I src -I src/includes

ASMFLAGS = -g -f elf64 -F dwarf -i src/ -Wall

LDFLAGS = -m elf_x86_64 \
	-nostdlib \
	-static \
	-z max-page-size=0x1000 \
	-z noexecstack \
	--gc-sections \
	-T linker.lds


# --------------------------------------------------
# Sources
# --------------------------------------------------

COMMON_SOURCES = $(shell find src -path 'src/arch' -prune -o -type f \( -name '*.cpp' -o -name '*.asm' \) -print)
ARCH_SOURCES   = $(shell find $(ARCH_DIR) -type f \( -name '*.cpp' -o -name '*.asm' \) -print 2>/dev/null)

SOURCES = $(COMMON_SOURCES) $(ARCH_SOURCES)

CPPFILES = $(filter %.cpp,$(SOURCES))
ASMFILES = $(filter %.asm,$(SOURCES))

OBJ = $(patsubst src/%.cpp,$(OBJDIR)/%.o,$(CPPFILES)) \
	  $(patsubst src/%.asm,$(OBJDIR)/%.o,$(ASMFILES))

DEPS = $(OBJ:.o=.d)


# --------------------------------------------------
# Default
# --------------------------------------------------

all: iso


# --------------------------------------------------
# Kernel
# --------------------------------------------------

kernel: $(BINDIR)/$(OUTPUT)

$(BINDIR)/$(OUTPUT): linker.lds $(OBJ)
	mkdir -p "$(dir $@)"
	$(LD) $(LDFLAGS) $(OBJ) -o $@

$(OBJDIR)/%.o: src/%.cpp
	mkdir -p "$(dir $@)"
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -MMD -MP -MF $(@:.o=.d) -c $< -o $@

$(OBJDIR)/%.o: src/%.asm
	mkdir -p "$(dir $@)"
	$(ASM) $(ASMFLAGS) -MD $(@:.o=.d) -MP $< -o $@


# --------------------------------------------------
# Limine
# --------------------------------------------------

$(LIMINE_ARCHIVE):
	curl -fL -o $@ https://github.com/Limine-Bootloader/Limine/releases/latest/download/limine-binary.tar.gz

$(LIMINE_DIR)/.extracted: $(LIMINE_ARCHIVE)
	tar -xzf $(LIMINE_ARCHIVE)
	touch $@


# --------------------------------------------------
# ISO
# --------------------------------------------------

iso: $(ISO)

$(ISO): $(BINDIR)/$(OUTPUT) $(LIMINE_DIR)/.extracted limine.conf
	rm -rf $(ISO_ROOT)

	mkdir -p $(ISO_ROOT)/boot/limine
	mkdir -p $(ISO_ROOT)/EFI/BOOT

	# Kernel
	cp -v $(BINDIR)/$(OUTPUT) $(ISO_ROOT)/boot/

	# Limine configuration
	cp -v limine.conf $(ISO_ROOT)/boot/limine/

	# Limine UEFI files
	cp -v $(LIMINE_DIR)/limine-uefi-cd.bin $(ISO_ROOT)/boot/limine/
	cp -v $(LIMINE_DIR)/BOOTX64.EFI $(ISO_ROOT)/EFI/BOOT/

	# Generate UEFI bootable ISO
	xorriso -as mkisofs \
		-R -r -J \
		--efi-boot boot/limine/limine-uefi-cd.bin \
		-efi-boot-part \
		--efi-boot-image \
		--protective-msdos-label \
		$(ISO_ROOT) \
		-o $(ISO)


# --------------------------------------------------
# Clean
# --------------------------------------------------

clean:
	rm -rf $(BUILD)
	rm -f $(ISO)
	rm -rf limine-binary/
	rm -f limine-binary.tar.gz

# --------------------------------------------------
# QEMU
# --------------------------------------------------

QEMU = qemu-system-x86_64

OVMF_CODE = /usr/share/OVMF/OVMF_CODE_4M.fd
OVMF_VARS = /usr/share/OVMF/OVMF_VARS_4M.fd
OVMF_VARS_COPY = $(BUILD)/OVMF_VARS.fd

QEMUFLAGS = \
	-machine q35 \
	-m 2G \
	-smp 2 \
	-drive if=pflash,format=raw,readonly=on,file=$(OVMF_CODE) \
	-drive if=pflash,format=raw,file=$(OVMF_VARS_COPY) \
	-cdrom $(ISO) \
	-boot order=d

run: iso
	cp -n $(OVMF_VARS) $(OVMF_VARS_COPY) || true
	$(QEMU) $(QEMUFLAGS)


# --------------------------------------------------
# Dependencies
# --------------------------------------------------

-include $(DEPS)

.PHONY: all kernel iso clean run