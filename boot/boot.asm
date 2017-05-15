; KalashOS - bootsektor svazku. Nacte kernel (KREL sektoru od zacatku svazku) na adresu
; 0x10000, prepne do 32bit protected mode a skoci do nej. Funguje na disku bez oddilu
; (kalashos.img, KREL = 65536 za svazkem FAT16) i v oddilu (KREL = 8 ve vyhrazenych sektorech);
; zacatek svazku na disku je v BPB. Kernel si tenhle sektor precte na 0x7C00 (disk.c).
bits 16
org 0x7C00

%ifndef KSECT                   ; pocet sektoru kernelu, dodava Makefile
%define KSECT 896
%endif
%define KREL  65536             ; mkusb.sh a instalator ji prepisou
%define KSEG  0x1000

        jmp short start
        nop
        times 62-($-$$) db 0    ; misto pro BPB, vyplni ho mkfs.fat (viz tools/mkimg.sh)

start:  cli
        jmp 0:.flat
.flat:  xor ax, ax
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov sp, 0x7C00
        sti
        cld
        mov [drive], dl
        mov ax, 0x0003          ; textovy rezim 80x25
        int 0x10
        mov si, msg_load
        call print
        mov eax, [0x7C1C]       ; zacatek svazku na disku (BPB)
        add eax, [krel]
        mov [dap.lba], eax

        mov ah, 0x41            ; umi BIOS LBA cteni?
        mov bx, 0x55AA
        mov dl, [drive]
        int 0x13
        jc error
        cmp bx, 0xAA55
        jne error

        mov cx, [ksect]
.next:  mov ax, cx
        cmp ax, 64
        jbe .fits
        mov ax, 64
.fits:  mov [dap.count], ax
        mov di, 4               ; skutecny disk se nekdy povede az napodruhe
.again: pusha
        mov si, dap
        mov ah, 0x42
        mov dl, [drive]
        int 0x13
        popa
        jnc .ok
        dec di
        jz error
        pusha
        xor ah, ah
        mov dl, [drive]
        int 0x13
        popa
        mov [dap.count], ax
        jmp .again
.ok:
        movzx eax, ax
        add [dap.lba], eax
        sub cx, ax
        shl ax, 5               ; sektory -> paragrafy
        add [dap.seg], ax
        test cx, cx
        jnz .next

        mov ax, 0x1003          ; vypnout HW blikani => 16 barev pozadi,
        xor bx, bx              ; blikani si resi kernel sam
        int 0x10

        mov ax, 0x2401          ; A20
        int 0x15
        in al, 0x92
        or al, 2
        and al, 0xFE
        out 0x92, al

        cli
        lgdt [gdtr]
        mov eax, cr0
        or al, 1
        mov cr0, eax
        jmp 0x08:pmode

error:  mov si, msg_err
        call print
.halt:  hlt
        jmp .halt

print:  lodsb
        test al, al
        jz .done
        mov ah, 0x0E
        mov bx, 7
        int 0x10
        jmp print
.done:  ret

bits 32
pmode:  mov ax, 0x10
        mov ds, ax
        mov es, ax
        mov fs, ax
        mov gs, ax
        mov ss, ax
        mov esp, 0x7C00
        jmp 0x08:(KSEG << 4)

msg_load db "KalashOS...", 0
msg_err  db " chyba disku!", 0

align 4
dap:    db 16, 0
.count: dw 0
.off:   dw 0
.seg:   dw KSEG
.lba:   dd 0, 0

align 8
gdt:    dq 0
        dq 0x00CF9A000000FFFF   ; kod  0..4 GB
        dq 0x00CF92000000FFFF   ; data 0..4 GB
gdtr:   dw gdtr - gdt - 1
        dd gdt

        times 494-($-$$) db 0   ; pevna mista, ctou a meni je disk.c, install.c a tools/mkusb.sh
krel    dd KREL
ksect   dw KSECT
media   db 0                    ; 1 = instalacni medium
drive   db 0                    ; cislo disku v BIOSu
        times 510-($-$$) db 0
        dw 0xAA55
