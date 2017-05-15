; Hlavicka PE32+ pro zavadec UEFI; za ni se vlozi prelozeny boot/efi.c (build/efi.raw)
bits 64
org 0
%define BODY 0x1000

        db "MZ"
        times 0x3C-($-$$) db 0
        dd pe
pe:     db "PE", 0, 0
        dw 0x8664, 2                    ; x86-64, dve sekce
        dd 0, 0, 0
        dw sections - opt, 0x0206
opt:    dw 0x020B
        db 1, 0
        dd body_end - body, 0, 0
        dd BODY                         ; vstup je hned na zacatku
        dd BODY
        dq 0                            ; ImageBase
        dd 0x1000, 0x200
        dw 0, 0, 0, 0, 0, 0
        dd 0
        dd image_end                    ; velikost v pameti
        dd 0x200, 0
        dw 10, 0                        ; aplikace EFI
        dq 0x10000, 0x10000, 0, 0
        dd 0, 6
        dd 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
        dd RELOC, 12                    ; tabulka relokaci, prazdna
sections:
        db ".text", 0, 0, 0
        dd TSIZE, BODY, TSIZE, body
        dd 0, 0
        dw 0, 0
        dd 0xE0000060
        db ".reloc", 0, 0
        dd 12, RELOC, 0x200, reloc
        dd 0, 0
        dw 0, 0
        dd 0x42000040
        times 0x200-($-$$) db 0
body:   incbin "build/efi.raw"
        align 0x200, db 0
body_end:
TSIZE   equ body_end - body
RELOC   equ BODY + ((TSIZE + 0xFFF) & ~0xFFF)
image_end equ RELOC + 0x1000
reloc:  dd RELOC, 12, 0
        times 0x200-($-reloc) db 0
