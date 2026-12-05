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
; a call and a return with the operand size prefix (a dword return address).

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
    add word [v2 - dat], 0x1234
    call sub1
    db 0x66, 0xe8                       ; call sub2 (o32: pushes a dword)
    dd sub2 - ($ + 4)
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
    align 16, db 0
dat:
v1: dw 0x1111
v2: dw 0x2222
    align 16, db 0
stk: times 256 db 0
file_end:
