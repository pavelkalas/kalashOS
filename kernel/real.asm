; Volani sluzeb BIOSu z 32bitoveho jadra: prepne do realneho rezimu, provede INT a vrati se.
; Jadro si tenhle kod zkopiruje na 0x8000 (bios.c); zasobnik realneho rezimu je pod 0x7C00.
bits 32
org 0x8000

        jmp near entry
        times 0x10-($-$$) db 0
r_eax   dd 0                    ; poradi je v bios.c (struct RmRegs)
r_ebx   dd 0
r_ecx   dd 0
r_edx   dd 0
r_esi   dd 0
r_edi   dd 0
r_ds    dw 0
r_es    dw 0
r_flags dw 0
r_int   dw 0

entry:  pushad
        pushfd
        cli
        sidt [pm_idt]
        mov [pm_esp], esp
        mov eax, cr0
        mov [pm_cr0], eax
        lgdt [gdtr]
        jmp 0x18:.pm16
bits 16
.pm16:  mov ax, 0x20            ; segmenty s limitem 64 KB, jak je realny rezim ceka
        mov ds, ax
        mov es, ax
        mov fs, ax
        mov gs, ax
        mov ss, ax
        lidt [rm_idt]
        mov eax, cr0
        and eax, 0x7FFFFFFE
        mov cr0, eax
        jmp 0:.rm
.rm:    xor ax, ax
        mov ds, ax
        mov fs, ax
        mov gs, ax
        mov ss, ax
        mov sp, 0x7C00
        mov al, [r_int]
        mov [.int + 1], al
        mov es, [r_es]
        mov eax, [r_eax]
        mov ebx, [r_ebx]
        mov ecx, [r_ecx]
        mov edx, [r_edx]
        mov esi, [r_esi]
        mov edi, [r_edi]
        mov ds, [r_ds]
        jmp short .go
.go:    sti
.int:   int 0
        cli
        mov [cs:r_ds], ds
        push cs
        pop ds
        mov [r_es], es
        mov [r_eax], eax
        mov [r_ebx], ebx
        mov [r_ecx], ecx
        mov [r_edx], edx
        mov [r_esi], esi
        mov [r_edi], edi
        pushf
        pop word [r_flags]
        cld
        in al, 0x92             ; kdyby BIOS vypnul A20
        test al, 2
        jnz .a20
        or al, 2
        and al, 0xFE
        out 0x92, al
.a20:   lgdt [gdtr]
        mov eax, cr0
        or al, 1
        mov cr0, eax
        jmp dword 0x08:.pm32
bits 32
.pm32:  mov ax, 0x10
        mov ds, ax
        mov es, ax
        mov fs, ax
        mov gs, ax
        mov ss, ax
        mov esp, [pm_esp]
        lidt [pm_idt]
        mov eax, [pm_cr0]       ; jadro muze mit zapnute strankovani
        mov cr0, eax
        popfd
        popad
        ret

align 8
gdt:    dq 0
        dq 0x00CF9A000000FFFF   ; kod a data 0..4 GB, stejne jako v zavadeci
        dq 0x00CF92000000FFFF
        dq 0x00009A000000FFFF   ; 16bitovy kod a data
        dq 0x000092000000FFFF
gdtr:   dw gdtr - gdt - 1
        dd gdt
rm_idt: dw 0x3FF
        dd 0
pm_idt: dw 0
        dd 0
pm_esp: dd 0
pm_cr0: dd 0
