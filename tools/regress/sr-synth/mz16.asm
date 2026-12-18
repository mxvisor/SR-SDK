;;
;;  Copyright (C) 2026 mxvisor
;;
;;  Permission is hereby granted, free of charge, to any person obtaining a copy of
;;  this software and associated documentation files (the "Software"), to deal in
;;  the Software without restriction, including without limitation the rights to
;;  use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
;;  of the Software, and to permit persons to whom the Software is furnished to do
;;  so, subject to the following conditions:
;;
;;  The above copyright notice and this permission notice shall be included in all
;;  copies or substantial portions of the Software.
;;
;;  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
;;  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
;;  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
;;  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
;;  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
;;  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
;;  SOFTWARE.
;;

; A real-mode DOS program (an MZ executable with 16-bit code and two segment
; relocations), made by nasm -f bin: movzx/movsx in 16-bit code, with and
; without the operand size prefix; a segment register from a 32-bit register;
; calls, jumps and returns with the operand size prefix (dword return
; addresses, far pointers m16:32, a target in a 32-bit register); push and
; pop of dwords, pushad/popad, pushfd/popfd, enter/leave with dwords;
; enter with nesting levels 1 to 3, with and without 66; lfs/lgs/les with a
; 32-bit register, mov r32/m, sreg and lea r32 with 66; jz and jmp with rel32
; over more than 32K; the address-size prefix 67: a 32-bit address, loop and
; jecxz with ECX, xlat with EBX, string instructions with ESI/EDI/ECX, and
; with an FS prefix; call, jz and jmp with rel16 more than 32K on (negative as
; signed words, IP wraps in the 64K of CS); salc and bound; a jump into the
; middle of an instruction, which has no code of its own.

bits 16
org 0
hdr:
    db 'MZ'
    dw (file_end - hdr) % 512           ; bytes in the last page
    dw (file_end - hdr + 511) / 512     ; pages
    dw (relocs_end - relocs) / 4        ; relocations
    dw (img - hdr) / 16                 ; header paragraphs
    dw 0x100, 0xffff                    ; min/max alloc
    dw (stk - img) / 16, 0x100          ; ss:sp
    dw 0                                ; checksum
    dw 0, 0                             ; ip, cs
    dw relocs - hdr                     ; relocation table
    dw 0                                ; overlay
relocs:
    dw r1 - img + 1, 0
    dw r2 - img + 1, 0
    dw r3 - img, 0
    dw r4 - img, 0
    dw r5 - img, 0
    dw r6 - img, 0
relocs_end:
    align 16, db 0
img:
r1: mov ax, (dat - img) / 16
    mov ds, ax
    movzx bx, byte [v1 - dat]
    db 0x0f, 0xb7, 0x1e                 ; movzx bx, word [v2]
    dw v2 - dat
    db 0x0f, 0xbf, 0x0e                 ; movsx cx, word [v2]
    dw v2 - dat
    db 0x0f, 0xb7, 0xd0                 ; movzx dx, ax
    db 0x0f, 0xbf, 0xf7                 ; movsx si, di
    db 0x66, 0x0f, 0xb7, 0x06           ; movzx eax, word [v1]
    dw v1 - dat
    db 0x66, 0x0f, 0xbf, 0xd8           ; movsx ebx, ax
    mov si, [v1 - dat]
    cmp ax, bx
    db 0xd6                             ; salc: AL from the CF of cmp
    bound ax, [v1 - dat]
    jc mid + 1                          ; nop, nop: the immediate of mov
mid:
    mov ax, 0x9090
    push eax                            ; 66 50
    push dword 0x12345678               ; 66 68
    db 0x66, 0x6a, 0xfe                 ; push dword -2 (66 6A)
    push dword [v1 - dat]               ; 66 FF /6
    o32 push ds                         ; 66 1E
    push esp                            ; 66 54
    pop esp                             ; 66 5C
    o32 pop ds                          ; 66 1F
    pop dword [v2 - dat]                ; 66 8F /0
    pop ecx                             ; 66 59
    pop edx
    pop esi
    pushad                              ; 66 60
    popad                               ; 66 61
    pushfd                              ; 66 9C
    popfd                               ; 66 9D
    lfs esi, [fp32 - dat]               ; 66 0F B4: m16:32
    lgs edi, [fp32 - dat]               ; 66 0F B5
    les ebx, [fp32 - dat]               ; 66 C4
    mov eax, ds                         ; 66 8C: zero-extended
    o32 mov [v1 - dat], ds              ; 66 8C: a word
    lea eax, [bx + si + 4]              ; 66 8D: the 16-bit offset zero-extended
    xor ebx, ebx
    mov ecx, 1
    mov ax, [ebx + ecx * 2 + (v1 - dat)] ; 67: [ebx + ecx*2 + disp], not cut to 16 bits
    mov dx, [ebp + 2]                   ; 67: SS with EBP
    lea edx, [ebx + 0x12345]            ; 67 66 8D: a 32-bit offset
    mov ecx, 3
.l67:
    a32 loop .l67                       ; 67 E2: ECX
    jecxz .j67                          ; 67 E3
    inc ax
.j67:
    a32 xlatb                           ; 67 D7: [EBX + AL]
    mov esi, v1 - dat
    mov edi, v2 - dat
    mov ecx, 2
    a32 rep movsb                       ; 67 F3 A4: ESI, EDI, ECX
    db 0xf3, 0x64, 0x67, 0xa5           ; rep movsw fs:[esi], es:[edi]
    call sub9                           ; jumps with rel32
    add word [v2 - dat], 0x1234
    call sub1
    db 0x66, 0xe8                       ; call sub2 (o32: pushes a dword)
    dd sub2 - ($ + 4)
    pushf                               ; a dword of flags for iretd
    pushf
    db 0x66, 0x9a                       ; call far iret_sub (o32), back with iretd
    dd iret_sub - img
r3: dw 0
    db 0x66, 0x9a                       ; call far far_sub (o32), back with retf (o32)
    dd far_sub - img
r4: dw 0
    db 0x66, 0xff, 0x1e                 ; call far [fp32] (m16:32)
    dw fp32 - dat
    db 0x66, 0x9a                       ; call far far_jmp (o32), on with jmp far [fp32]
    dd far_jmp - img
r5: dw 0
    mov edx, sub1 - img
    db 0x66, 0xff, 0xd2                 ; call edx
    push ax                             ; a dword for ret 4
    push ax
    db 0x66, 0xe8                       ; call sub3 (o32), back with ret 4 (o32)
    dd sub3 - ($ + 4)
    db 0x66, 0xe8                       ; call sub4 (o32), on with jmp edx to sub2
    dd sub4 - ($ + 4)
    db 0x66, 0xe8                       ; call sub5 (o32): enter/leave with 66
    dd sub5 - ($ + 4)
    call sub6                           ; enter with nesting levels
r2: mov ax, (dat - img) / 16
    mov es, ax
    db 0x66, 0x8e, 0xc1                 ; mov es, ecx (the low word of ecx)
    mov ax, 0x4c00
    int 0x21
sub1:
    mov ax, [v1 - dat]
    add ax, [v2 - dat]
    ret
sub2:
    inc ax
    db 0x66, 0xc3                       ; ret (o32: pops a dword)
iret_sub:
    db 0x66, 0xcf                       ; iretd
far_sub:
    inc bx
    db 0x66, 0xcb                       ; retf (o32: pops dwords)
far_jmp:
    db 0x66, 0xff, 0x2e                 ; jmp far [fp32] (m16:32)
    dw fp32 - dat
sub3:
    db 0x66, 0xc2, 4, 0                 ; ret 4 (o32)
sub4:
    mov edx, sub2 - img
    db 0x66, 0xff, 0xe2                 ; jmp edx
sub5:
    o32 enter 8, 0                      ; 66 C8: push ebp, ebp = sp
    mov ax, [bp - 2]
    o32 leave                           ; 66 C9: sp = bp, pop ebp
    db 0x66, 0xc3                       ; ret (o32)
sub6:
    enter 4, 1                          ; level 1: pushes the new bp
    call sub7
    leave
    ret
sub7:
    enter 2, 3                          ; level 3: two enclosing bp and the new one
    mov ax, [bp - 4]
    db 0x66, 0xe8                       ; call sub8 (o32)
    dd sub8 - ($ + 4)
    leave
    ret
sub8:
    o32 enter 8, 2                      ; level 2 with 66: dwords
    o32 leave
    db 0x66, 0xc3                       ; ret (o32)
big_tgt2:
    ret
sub9:
    db 0xe8                             ; call big_sub (rel16 more than 32K on)
    dw (big_sub - ($ + 2)) & 0xffff
    cmp ax, bx
    db 0x0f, 0x84                       ; jz big_tgt (rel16 more than 32K on)
    dw (big_tgt - ($ + 2)) & 0xffff
    db 0x66, 0x0f, 0x84                 ; jz big_tgt (rel32, more than 32K on)
    dd big_tgt - ($ + 4)
    db 0x66, 0xe9                       ; jmp big_tgt (rel32)
    dd big_tgt - ($ + 4)
    times 0x8100 db 0                   ; not code
big_tgt:
    ret
big_sub:
    inc cx
    db 0xe9                             ; jmp big_tgt2 (rel16 more than 32K back, positive)
    dw (big_tgt2 - ($ + 2)) & 0xffff
    align 16, db 0
dat:
v1: dw 0x1111
v2: dw 0x2222
fp32: dd far_sub - img                ; a far pointer m16:32
r6: dw 0
    align 16, db 0
stk: times 256 db 0
file_end:
