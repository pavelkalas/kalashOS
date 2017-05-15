; KalashOS - hlavni zaznam disku (MBR): najde aktivni oddil a spusti jeho bootsektor.
bits 16
org 0x600

        cli
        xor ax, ax
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov sp, 0x7C00
        sti
        cld
        mov si, 0x7C00          ; uvolnit misto bootsektoru oddilu
        mov di, 0x600
        mov cx, 256
        rep movsw
        jmp 0:.moved
.moved: test dl, 0x80           ; nektere BIOSy cislo disku nepredaji
        jnz .drive
        mov dl, 0x80
.drive: mov si, table
        mov cx, 4
.find:  test byte [si], 0x80
        jnz .found
        add si, 16
        loop .find
        mov si, msg_none
        jmp error
.found: mov eax, [si + 8]
        mov [dap.lba], eax
        mov bp, 4
.read:  push si
        push dx
        mov si, dap
        mov ah, 0x42
        int 0x13
        pop dx
        pop si
        jnc .check
        push dx
        xor ah, ah
        int 0x13
        pop dx
        dec bp
        jnz .read
        mov si, msg_err
        jmp error
.check: cmp word [0x7DFE], 0xAA55
        jne .bad
        jmp 0:0x7C00
.bad:   mov si, msg_none

error:  lodsb
        test al, al
        jz .halt
        mov ah, 0x0E
        mov bx, 7
        int 0x10
        jmp error
.halt:  hlt
        jmp .halt

msg_none db "KalashOS: na disku neni system.", 0
msg_err  db "KalashOS: chyba disku!", 0

align 4
dap:    db 16, 0
        dw 1, 0x7C00, 0
.lba:   dd 0, 0

        times 440-($-$$) db 0
        dd 0                    ; podpis disku doplni instalator
        dw 0
table:  times 64 db 0
        dw 0xAA55
