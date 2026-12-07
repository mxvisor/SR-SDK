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


; A real-mode DOS program (an MZ, made by nasm -f bin) that goes to the unreal
; mode as such programs do: lgdt, PE on in CR0 (mov cr0), FS, GS and ES
; loaded with a flat selector, PE off; then 32-bit addresses (67) through FS
; beyond the megabyte, and a string copy with ESI/EDI/ECX; smsw and lmsw; a far
; return (CS through the runtime).  While PE is on, a far jump to the code
; selector 10h (its base in mz16u.cfg: real_mode_selector), and back with a far
; jump to a real-mode segment; then push and mov of segment registers, which
; give the selector loaded last.  SR.cfg: mz16u.cfg (real_mode_unreal).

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
    dw r2 - img + 3, 0                  ; the segment of the far jump back to real mode
relocs_end:
    align 16, db 0
img:
r1: mov ax, (dat - img) / 16
    mov ds, ax
    ; the linear address of the GDT: DS * 16 + gdt
    xor eax, eax
    mov ax, ds
    shl eax, 4
    add eax, gdt - dat
    mov [gdtr - dat + 2], eax
    cli
    lgdt [gdtr - dat]
    mov eax, cr0
    or al, 1
    mov cr0, eax                        ; PE on
    jmp 0x10:(pm - img)                 ; selector 10h: 16-bit code, base 10200h (mz16u.cfg)
pm:
    mov bx, 8
    mov fs, bx                          ; base 0, limit 4G
    mov gs, bx
    mov es, bx
    and al, 0xfe
    mov cr0, eax                        ; PE off: FS and GS keep their bases
r2: jmp 0:(back - img)                  ; CS a real-mode segment again (relocated)
back:
    push fs                             ; the selector 8 the program loaded, not base >> 4
    pop ax
    mov dx, gs
    push cs                             ; the segment of the far jump
    pop cx
    smsw dx                             ; the low word of CR0
    lmsw dx                             ; PE stays off
    sti
    ; beyond the megabyte through FS
    mov edi, 0x110000
    mov dword [fs:edi], 0x12345678
    mov eax, [fs:edi]
    mov ebx, [fs:dword 0x110000]
    ; a copy of 16 dwords from the program's data to 1 MiB + 64 KiB + 16
    xor esi, esi
    mov si, ds
    shl esi, 4
    add esi, v1 - dat
    add edi, 16
    mov ecx, 16
    db 0xf3, 0x64, 0x67, 0x66, 0xa5     ; rep movsd fs:[esi], es:[edi] (67: ESI, EDI, ECX)
    ; a far return: CS through the runtime (the base from the GDT while PE is on)
    push cs
    call farsub
    mov ax, 0x4c00
    int 0x21
farsub:
    retf
    align 16, db 0
dat:
gdtr:
    dw gdt_end - gdt - 1
    dd 0
    align 8, db 0
gdt:
    dq 0                                ; the null descriptor
    dw 0xffff, 0                        ; 8: data, base 0, limit 4G
    db 0, 0x92, 0xcf, 0
    dw 0xffff, 0x0200                   ; 10h: 16-bit code, base 10200h (the load segment 1020h)
    db 0x01, 0x9a, 0x00, 0
gdt_end:
v1: times 16 dd 0x11111111
    align 16, db 0
stk: times 256 db 0
file_end:
