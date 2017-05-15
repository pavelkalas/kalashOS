; Vstup do kernelu + obsluha preruseni
bits 32
extern kmain, isr_handler, __bss_start, __bss_end
global _start, isr_table

section .text.start
_start: cli
        cld
        mov edi, __bss_start
        mov ecx, __bss_end
        sub ecx, edi
        shr ecx, 2
        xor eax, eax
        rep stosd
        mov esp, stack_top
        call kmain
.halt:  hlt
        jmp .halt

section .text
%assign i 0
%rep 48
isr%[i]:
%if (i == 8) || (i >= 10 && i <= 14) || (i == 17) || (i == 21) || (i == 29) || (i == 30)
%else
        push dword 0            ; vyjimky bez chyboveho kodu
%endif
        push dword i
        jmp isr_common
%assign i i+1
%endrep

isr_common:
        pushad
        cld
        push esp
        call isr_handler
        add esp, 4
        popad
        add esp, 8
        iret

section .rodata
isr_table:
%assign i 0
%rep 48
        dd isr%[i]
%assign i i+1
%endrep

section .bss
align 16
        resb 2097152            ; 2 MB, skripty potrebuji hlubokou rekurzi
stack_top:

section .note.GNU-stack noalloc noexec nowrite progbits

section .rodata
global real_bin, real_end, mbr_bin
real_bin:
        incbin "build/real.bin"
real_end:
mbr_bin:
        incbin "build/mbr.bin"
