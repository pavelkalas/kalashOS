; KalashOS - bootsektor. Nacte kernel, ktery lezi hned za svazkem FAT16
; (od sektoru KLBA), na adresu 0x10000, prepne do 32bit protected mode a skoci do nej.
bits 16
org 0x7C00

%ifndef KSECT                   ; pocet sektoru kernelu, dodava Makefile
%define KSECT 896
%endif
%define KLBA  65536             ; stejna hodnota je v tools/mkimg.sh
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

        mov ah, 0x41            ; umi BIOS LBA cteni?
        mov bx, 0x55AA
        mov dl, [drive]
        int 0x13
        jc error
        cmp bx, 0xAA55
        jne error

        mov cx, KSECT
.next:  mov ax, cx
        cmp ax, 64
        jbe .fits
        mov ax, 64
.fits:  mov [dap.count], ax
        push cx
        push ax
        mov si, dap
        mov ah, 0x42
        mov dl, [drive]
        int 0x13
        pop ax
        pop cx
        jc error
        add [dap.lba], ax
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
drive    db 0

align 4
dap:    db 16, 0
.count: dw 0
.off:   dw 0
.seg:   dw KSEG
.lba:   dd KLBA, 0

align 8
gdt:    dq 0
        dq 0x00CF9A000000FFFF   ; kod  0..4 GB
        dq 0x00CF92000000FFFF   ; data 0..4 GB
gdtr:   dw gdtr - gdt - 1
        dd gdt

        times 510-($-$$) db 0
        dw 0xAA55
