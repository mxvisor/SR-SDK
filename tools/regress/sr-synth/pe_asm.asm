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

; A Win32 PE (nasm -f win32, linked by MinGW) with the instruction forms whose
; fixups or operands SR has had trouble with: an address that is in two
; operands, an address in a displacement and an immediate, movzx/movsx with a
; 16-bit destination, writes to an absolute address (no fixup) from every kind
; of general register, a jump table; every cmovcc (r32 and r16, register and
; memory sources), div and idiv by a byte in memory; seto/setno/setp/setnp;
; cmpxchg and xadd with lock, to memory and to a register; fcomi, fcomip,
; fucomi, fucomip and every fcmovcc.

bits 32
extern _ExitProcess@4
extern __imp__ExitProcess@4
global _start

section .text
_start:
    imul eax, [var1], var1          ; the same address in two operands
    mov dword [var1], var1
    cmp dword [var2], var1
    mov dword [var2+eax*4], var2
    push var1
    push dword [var2]
    mov eax, [tab+ecx*4]
    jmp [jtab+eax*4]
l1: db 0x66, 0x0f, 0xb7, 0x0d       ; movzx cx, word [var1]
    dd var1
    db 0x66, 0x0f, 0xbf, 0x15       ; movsx dx, word [var2]
    dd var2
    db 0x66, 0x0f, 0xb7, 0xd8       ; movzx bx, ax
    db 0x66, 0x0f, 0xbf, 0xf7       ; movsx si, di
    mov ax, [var1]
    add word [var2], 0x1234
    lea esi, [var1+8]
    mov edi, var2+4
    test byte [var3], 1
    call sub1
    mov [dword 0x1234], al          ; absolute addresses: no fixup
    mov [dword 0x1234], ah
    mov [dword 0x1234], bh
    mov [dword 0x1234], ax
    mov [dword 0x1234], di
    mov [dword 0x1234], eax
    mov [dword 0x1234], edi
    ; cmovcc: each condition after a flag-setting instruction; r32 and r16
    ; destinations, register and memory sources (a fixup in the memory one)
    cmp eax, ebx
    cmovo ecx, edx
    cmovno ecx, [var1]
    cmovb ecx, edx
    cmovae ecx, [var1+4]
    cmovz si, di
    cmovnz si, [var1]
    cmovbe ecx, edx
    cmova ecx, [var2+eax*4]
    sub eax, 5
    cmovs edx, eax
    cmovns edx, [var1]
    cmovp ebp, ecx
    cmovnp ebp, [var1]
    cmovl edi, esi
    cmovge di, word [var1+2]
    cmovle eax, ecx
    cmovg eax, [var1+8]
    ; div and idiv by a byte in memory: AX / [m8] -> AL, remainder AH
    mov ax, 1000
    div byte [var3]
    movsx ax, al
    idiv byte [var3]
    div byte [ecx+var1]
    ; seto, setno, setp, setnp (register and memory)
    add eax, ebx
    seto cl
    setno byte [var3]
    setp ch
    setnp byte [var3]
    ; cmpxchg and xadd (lock, memory and register), the flags read after them
    mov eax, 1
    lock cmpxchg [var1+4], ecx
    jnz l3
    cmpxchg edx, ebx
    jb l3
    lock xadd [var1+8], edx
    js l3
    xadd esi, edi
    jo l3
    xadd eax, eax
l3: setz al
    ; fcomi, fcomip, fucomi, fucomip (the flags of a compare of floats) and fcmovcc
    fld dword [fv1]
    fld dword [fv2]
    fcomi st0, st1
    jb l4
    fucomi st0, st1
    jp l4
    fcmovb st0, st1
    fcmove st0, st1
    fcmovbe st0, st1
    fcmovu st0, st1
    fcmovnb st0, st1
    fcmovne st0, st1
    fcmovnbe st0, st1
    fcmovnu st0, st1
    fcomip st0, st1
    seta cl
    fldz
    fucomip st0, st1
    setbe ch
    fstp dword [fv1]
l4: setz al
l2: push 0
    call [__imp__ExitProcess@4]
sub1:
    mov eax, [esp+4]
    add eax, [var1+eax*4]
    ret

section .data
var1: dd 1, 2, 3, 4
var2: dd var1, var2, 0
var3: db 7
tab:  dd var1, var2, var3
fv1:  dd 1.5
fv2:  dd -2.25
jtab: dd l1, l2
