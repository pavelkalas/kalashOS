; KalashOS - zavadec z CD (El Torito bez emulace, vyrabi tools/mkiso.py). BIOS ho nahraje na 0x7C00.
; Na CD je od sektoru VOL cely svazek jako na flashce; odsud se nacte jeho bootsektor a jadro.
; Zbytek svazku si pak do pameti nacte jadro samo (bios.c), na CD se zapisovat neda.
bits 16
org 0x600
%define VOL 512                 ; v sektorech CD po 2048 bajtech
%define VBR 0x7C00

start:  cli
        xor ax, ax
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov sp, 0x7C00
        cld
        mov si, 0x7C00          ; uhnout, na 0x7C00 patri bootsektor svazku
        mov di, 0x600
        mov cx, 1024
        rep movsw
        jmp 0:.here
.here:  sti
        mov [drive], dl
        mov ax, 0x0003
        int 0x10
        mov si, msg_load
        call print

        mov word [dap.count], 1
        mov word [dap.seg], 0x1000
        mov dword [dap.lba], VOL
        call read
        push ds
        mov ax, 0x1000
        mov ds, ax
        xor si, si
        mov di, VBR
        mov cx, 256
        rep movsw
        pop ds
        mov byte [VBR + 500], 2         ; pro jadro: svazek je na CD (disk.c)
        mov al, [drive]
        mov [VBR + 501], al

        mov eax, [VBR + 494]            ; jadro
        shr eax, 2
        add eax, VOL
        mov [dap.lba], eax
        mov cx, [VBR + 498]
        add cx, 3
        shr cx, 2
.next:  mov ax, cx
        cmp ax, 16
        jbe .fits
        mov ax, 16
.fits:  mov [dap.count], ax
        call read
        mov ax, [chunk]
        movzx eax, ax
        add [dap.lba], eax
        sub cx, ax
        shl ax, 7                       ; sektory CD -> paragrafy
        add [dap.seg], ax
        test cx, cx
        jnz .next

        mov ax, 0x1003
        xor bx, bx
        int 0x10
        mov ax, 0x2401                  ; A20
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

read:   mov ax, [dap.count]
        mov [chunk], ax
        mov di, 8                       ; mechanika se obcas teprve roztaci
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
        mov ax, [chunk]
        mov [dap.count], ax
        jmp .again
.ok:    ret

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
        jmp 0x08:0x10000

msg_load db "KalashOS...", 0
msg_err  db " chyba CD!", 0
drive   db 0
chunk   dw 0

align 4
dap:    db 16, 0
.count: dw 0
.off:   dw 0
.seg:   dw 0
.lba:   dd 0, 0

align 8
gdt:    dq 0
        dq 0x00CF9A000000FFFF
        dq 0x00CF92000000FFFF
gdtr:   dw gdtr - gdt - 1
        dd gdt
        times 2048-($-$$) db 0
