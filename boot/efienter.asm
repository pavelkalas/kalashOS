; Prechod z 64bitoveho UEFI do 32bitoveho jadra. Kod se nejdriv zkopiruje na 0x8000 (efi.c),
; protoze jadro si prepise celou pamet od 1 MB.
bits 64
global enter, tramp, tramp_end

section .text
enter:  mov ebx, edi                    ; odkud je jadro
        mov ecx, esi                    ; kolik bajtu
        mov eax, 0x8000
        jmp rax

%define AT(x) (0x8000 + (x - tramp))
tramp:  lgdt [abs AT(gdtr)]
        mov esp, 0x7C00
        push qword 0x18
        push qword AT(comp)
        retfq
bits 32
comp:   mov ax, 0x10
        mov ds, ax
        mov es, ax
        mov fs, ax
        mov gs, ax
        mov ss, ax
        mov eax, cr0
        and eax, 0x7FFFFFFF             ; vypnout strankovani a dlouhy rezim
        mov cr0, eax
        mov edx, ecx
        mov ecx, 0xC0000080
        push edx
        rdmsr
        and eax, 0xFFFFFEFF
        wrmsr
        pop ecx
        xor eax, eax
        mov cr3, eax
        mov cr4, eax
        mov eax, 0x11                   ; jen PE a ET, mezipamet zapnuta
        mov cr0, eax
        mov esi, ebx
        mov edi, 0x10000
        add ecx, 3
        shr ecx, 2
        cld
        rep movsd
        mov eax, 0x10000
        jmp 0x08:AT(go)
go:     jmp eax

align 8
gdt:    dq 0
        dq 0x00CF9A000000FFFF           ; stejne poradi jako v boot.asm
        dq 0x00CF92000000FFFF
        dq 0x00CF9A000000FFFF
gdtr:   dw gdtr - gdt - 1
        dq AT(gdt)
tramp_end:

section .note.GNU-stack noalloc noexec nowrite progbits
