# KalashOS - build (Linux/WSL): nasm gcc binutils dosfstools mtools qemu-system-x86
MAKEFLAGS += -j6
IMG      := kalashos.img
B        := build
CFLAGS   := -m32 -march=i486 -std=gnu11 -Os -ffreestanding -funsigned-char \
            -finput-charset=UTF-8 -fexec-charset=CP852 -fno-pic -fno-stack-protector \
            -fno-asynchronous-unwind-tables -fno-tree-loop-distribute-patterns \
            -fcf-protection=none -fno-strict-aliasing -mpreferred-stack-boundary=2 -Wall -Wextra -Wno-format-security
# BearSSL: bez instrukci SSE/AES-NI (kernel je nezapina) a bez sluzeb OS
SSLDIR   := third_party/bearssl
SSLFLAGS := -Ithird_party/shim -I$(SSLDIR)/inc -I$(SSLDIR)/src -DBR_AES_X86NI=0 -DBR_SSE2=0 -DBR_RDRAND=0 \
            -DBR_USE_URANDOM=0 -DBR_USE_GETENTROPY=0 -DBR_USE_UNIX_TIME=0 -DBR_USE_WIN32_TIME=0 -DBR_USE_WIN32_RAND=0
SSLOBJS  := $(patsubst $(SSLDIR)/src/%.c,$(B)/ssl/%.o,$(filter-out %/sysrng.c,$(shell find $(SSLDIR)/src -name '*.c')))
OBJS     := $(B)/entry.o $(patsubst kernel/%.c,$(B)/%.o,$(wildcard kernel/*.c))

.PHONY: all run test clean newdisk samples usb iso update

all: $(IMG)

$(B):
	mkdir -p $@

$(B)/boot.bin: boot/boot.asm $(B)/kernel.bin | $(B)
	nasm -f bin -dKSECT=$$(( ($$(stat -c %s $(B)/kernel.bin) + 511) / 512 )) $< -o $@

$(B)/real.bin: kernel/real.asm | $(B)
	nasm -f bin $< -o $@

$(B)/mbr.bin: boot/mbr.asm | $(B)
	nasm -f bin $< -o $@

# Zavadec pro UEFI: 64bitova plocha binarka a pred ni hlavicka PE
$(B)/efiboot.o: boot/efi.c Makefile | $(B)
	gcc -m64 -std=gnu11 -Os -ffreestanding -ffunction-sections -fpie -fshort-wchar -mno-red-zone -mgeneral-regs-only -fno-stack-protector \
	    -fno-asynchronous-unwind-tables -fcf-protection=none -fno-tree-loop-distribute-patterns -finput-charset=UTF-8 -Wall -Wextra -c $< -o $@

$(B)/efienter.o: boot/efienter.asm | $(B)
	nasm -f elf64 $< -o $@

$(B)/efi.raw: $(B)/efiboot.o $(B)/efienter.o boot/efi.ld
	ld -m elf_x86_64 -T boot/efi.ld -o $(B)/efiboot.elf $(B)/efiboot.o $(B)/efienter.o
	objcopy -O binary $(B)/efiboot.elf $@

$(B)/bootx64.efi: boot/efihead.asm $(B)/efi.raw
	nasm -f bin $< -o $@

$(B)/entry.o: kernel/entry.asm $(B)/real.bin $(B)/mbr.bin | $(B)
	nasm -f elf32 $< -o $@

$(B)/%.o: kernel/%.c kernel/kernel.h kernel/edit.h Makefile | $(B)
	gcc $(CFLAGS) -c $< -o $@

$(B)/krb.o $(B)/domain.o: kernel/krb.h
$(B)/http.o $(B)/auth.o $(B)/update.o $(B)/krb.o: CFLAGS += -Ithird_party/shim -I$(SSLDIR)/inc
$(B)/http.o: kernel/cacerts.inc
$(B)/update.o: kernel/updkey.inc
$(B)/boot.o: kernel/logo.inc
$(B)/video.o: kernel/font.inc

$(B)/ssl/%.o: $(SSLDIR)/src/%.c Makefile
	@mkdir -p $(@D)
	@gcc $(CFLAGS) $(SSLFLAGS) -c $< -o $@

$(B)/libssl.a: $(SSLOBJS)
	@rm -f $@
	@ar rcs $@ $^

$(B)/kernel.elf: $(OBJS) $(B)/libssl.a kernel/kernel.ld
	ld -m elf_i386 -T kernel/kernel.ld -Map $(B)/kernel.map -o $@ $(OBJS) $(B)/libssl.a $$(gcc -m32 -print-libgcc-file-name)

$(B)/kernel.bin: $(B)/kernel.elf
	objcopy -O binary $< $@

# Existujici obraz se jen aktualizuje (boot + kernel), soubory na disku C: zustanou
$(B)/data.pak: $(wildcard data/*) $(B)/bootx64.efi tools/mkpack.sh | $(B)
	sh tools/mkpack.sh $@ $(sort $(wildcard data/*)) $(B)/bootx64.efi

$(IMG): $(B)/boot.bin $(B)/kernel.bin $(B)/data.pak tools/mkimg.sh
	sh tools/mkimg.sh $(B)/boot.bin $(B)/kernel.bin $@

run: $(IMG)
	sh tools/run.sh $(IMG)

# Instalacni obraz na flashku; po startu nabidne instalaci na disk pocitace
usb: kalashos-usb.img
kalashos-usb.img: $(B)/boot.bin $(B)/mbr.bin $(B)/kernel.bin $(B)/data.pak tools/mkusb.sh tools/addfiles.sh $(wildcard disk/* disk/*/*)
	sh tools/mkusb.sh $(B)/boot.bin $(B)/mbr.bin $(B)/kernel.bin $@

# Instalacni CD; vyrobi ho i isogen.bat
iso: kalashos.iso
$(B)/cdboot.bin: boot/cdboot.asm | $(B)
	nasm -f bin $< -o $@

kalashos.iso: $(B)/cdboot.bin $(B)/boot.bin $(B)/mbr.bin $(B)/kernel.bin $(B)/data.pak tools/mkusb.sh tools/mkiso.py tools/addfiles.sh $(wildcard disk/* disk/*/*)
	SECS=32768 sh tools/mkusb.sh $(B)/boot.bin $(B)/mbr.bin $(B)/kernel.bin $(B)/cd.raw
	python3 tools/mkiso.py $(B)/cd.raw $(B)/cdboot.bin $@

# Podepsany balicek pro prikaz UPDATE; po nahrani na GitHub si ho pocitace s KalashOS stahnou
update: $(B)/boot.bin $(B)/kernel.bin $(B)/data.pak tools/mkupd.sh
	sh tools/mkupd.sh $(B)/boot.bin $(B)/kernel.bin $(B)/data.pak update/kalashos.upd

test: $(IMG)
	python3 tools/test.py $(B)/boot.bin $(B)/kernel.bin

# Doplni ukazkove skripty na existujici disk (nic neprepise; KalashOS nesmi bezet)
samples: $(IMG)
	sh tools/addfiles.sh $(IMG)

clean:
	rm -rf $(B)

# POZOR: smaze vsechny soubory ulozene v KalashOS
newdisk:
	rm -f $(IMG)
	$(MAKE) $(IMG)
