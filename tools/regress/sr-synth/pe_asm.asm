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
; fucomi, fucomip and every fcmovcc; the frame of MSVC's SEH (fs:0), bt, bts,
; btr and btc to registers and to memory, bsf and bsr from memory, bswap, shld
; and shrd to registers and to memory (count in cl or an immediate, the flags
; read after them) and the
; switch of MSVC (an index table of bytes, then a jump table); bsf/bsr, bt*,
; cmpxchg/xadd, shld/shrd and lea of 16 and 8 bits in 32-bit code; rol/ror
; of memory, shifts of a word in memory by cl, every rcl/rcr; ficom, ficomp,
; fist to a word, fldl2t, fyl2xp1, fincstp, fdecstp, ffree and fnop; flags
; read at the return point of a call, which the rets of the callee leave; ret
; and retf with the operand size prefix (66 C3, 66 CA).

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
    ; the frame of MSVC's SEH
    push ebp
    mov ebp, esp
    push -1
    push seh1
    mov eax, [fs:0]
    push eax
    mov [fs:0], esp
    sub esp, 16
    bt eax, ecx
    jc l5
    bts ecx, edx
    btr ecx, edx
    btc ecx, edx
    bts dword [var1], 3
    btr dword [var1], 3
    btc dword [var1], ecx
    bt dword [var1], ecx
    setc al
l5: bsf eax, [var2]
    bsr edx, [var2]
    setz cl
    bswap esi
    shld eax, edx, 4
    shrd eax, edx, cl
    shld [var1], edx, 7
    shrd [var1], ecx, cl
    shld [var1], esi, cl
    shrd [var1], edi, 9
    test eax, eax
    jz l6
    ; the flags of shld and shrd: OF of a count of 1, CF, SF, PF, ZF
    shld eax, edx, 1
    seto bl
    shrd eax, edx, cl
    setc bh
    shld [var1], esi, cl
    sets dl
    shrd [var1], edi, 9
    setp dh
    jz l6
    ; 16- and 8-bit forms in 32-bit code
    bsf ax, si
    bsr ax, [var1]
    setz cl
    bts ax, 3
    bts ax, si
    btr ax, si
    btc ax, si
    setc cl
    cmpxchg [var1], ax
    cmpxchg [var3], bl
    setz cl
    xadd ax, si
    xadd [var3], al
    sets cl
    shld ax, si, cl
    shrd word [var1], si, 3
    setc cl
    shld word [var1], si, cl
    seto cl
    lea si, [ebx+eax*2+4]
    ; rotations: memory, by cl, rcl/rcr of every form
    rol dword [var1], cl
    ror byte [var3], 3
    rol word [var1], 1
    shl word [var1], cl
    clc
    rcl eax, cl
    rcr dword [var1], 3
    rcl byte [var3], 1
    rcr ax, cl
    setc cl
    rcl bh, 5
    seto ch
    ; x87: ficom, ficomp, fist m16, fldl2t, fyl2xp1, fincstp, fdecstp, ffree, fnop
    fild dword [var1]
    ficom dword [var1]
    ficomp word [var1]
    fist word [var2]
    fldl2t
    fld1
    fyl2xp1
    fincstp
    fdecstp
    ffree st1
    fnop
    fstp dword [fv1]
    ; the switch of MSVC: an index table of bytes, then a jump table
    movzx eax, byte [btab+ecx]
    jmp [jtab2+eax*4]
l6: mov ecx, [ebp-16]
    mov [fs:0], ecx
    mov esp, ebp
    pop ebp
    ; flags that a callee leaves for its caller (the CRT's argument loaders return ZF),
    ; read at the return point: from the rets of the callee, not from before the call
    cmp eax, ebx
    call rf1
    jz l2
    mov ecx, 5
    call rf2
    setc al
    call rf3
    jnz l2
    ; rets with the operand size prefix: a word of offset (and of cs) is popped
    jz ro16a
    jc ro16b
l2: push 0
    call [__imp__ExitProcess@4]
seh1:
    xor eax, eax
    ret
sub1:
    mov eax, [esp+4]
    add eax, [var1+eax*4]
    ret
rf1:
    cmp ecx, 7
    ret
rf2:
    test ecx, ecx
    jz .z
    cmp ecx, 3
    ret
.z: stc
    ret
rf3:
    mov edx, 1
    jmp rf1                         ; its rets are those of rf1
ro16a:
    o16 ret
ro16b:
    o16 retf 4

section .data
var1: dd 1, 2, 3, 4
var2: dd var1, var2, 0
var3: db 7
tab:  dd var1, var2, var3
fv1:  dd 1.5
fv2:  dd -2.25
jtab: dd l1, l2
btab: db 0, 1, 1, 0
jtab2: dd l6, l2
