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


; A 16-bit protected-mode DOS program as an NE executable of Borland's RTM
; (made by nasm -f bin, the header by hand): a code segment and a data
; segment (the automatic data, with the stack), and the relocations SR is the
; loader of: a selector of a segment (mov ax, seg), a far pointer to a code
; segment (a far call), an absolute import of KERNEL (__0040H, an offset
; relocation whose value is a selector),
; a far call to an imported function (KERNEL's thunk); the selector of the
; data segment has two places, chained through the words at them.  The code loads segment registers from selectors
; (x86_segment16), pushes and pops them, and makes far calls and returns.

ALIGN_SHIFT equ 4

bits 16
section hdr start=0 vstart=0
mz:
    db 'MZ'
    dw 0x80                             ; bytes in the last page: the stub ends at 0x80
    dw 1                                ; pages
    dw 0                                ; relocations
    dw 4                                ; header paragraphs
    dw 0, 0xffff                        ; min/max alloc
    dw 0, 0x80                          ; ss:sp
    dw 0                                ; checksum
    dw 0, 0                             ; ip, cs
    dw 0x40                             ; relocation table (0x40: a new executable)
    dw 0                                ; overlay
    times 0x3c - ($ - mz) db 0
    dd ne - mz                          ; e_lfanew
    times 0x80 - ($ - mz) db 0

ne:
    db 'NE', 5, 10                      ; signature, linker version
    dw entrytab - ne, entrytab_end - entrytab   ; entry table, its length
    dd 0                                ; CRC
    dw 0x0302                           ; flags: multiple data, protected mode only
    dw 2                                ; automatic data segment
    dw 0x400, 0x800                     ; heap, stack
    dw start, 1                         ; CS:IP
    dw stack_top, 2                     ; SS:SP
    dw 2, 1                             ; segments, modules
    dw 0                                ; non-resident names, length
    dw segtab - ne                      ; segment table
    dw restab - ne                      ; resource table
    dw resname - ne                     ; resident names
    dw modref - ne                      ; module references
    dw impname - ne                     ; imported names
    dd 0                                ; non-resident names (from the file start)
    dw 0                                ; movable entries
    dw ALIGN_SHIFT                      ; sector shift
    dw 0                                ; resource segments
    db 1, 0                             ; OS (OS/2: RTM's), other flags
    dw 0, 0, 0, 0                       ; gangload, swap area, Windows version

segtab:     ; sector, length, flags (1: data, 0x100: relocations), minimum allocation
    dw (code_file >> ALIGN_SHIFT), code_end - code_start, 0x0100, code_end - code_start
    dw (data_file >> ALIGN_SHIFT), data_end - data_start, 0x0001, 0
restab:
resname:
    db 4, 'NE16', 0, 0
    db 0
modref:
    dw kernel_name - impname
impname:
    db 0
kernel_name:
    db 6, 'KERNEL'
entrytab:
    db 0
entrytab_end:
    align 16, db 0

code_file equ $ - mz
section code follows=hdr vstart=0 align=16
code_start:
start:
r_ds: mov ax, r_es + 1 - code_start     ; the selector of segment 2; the next place of the chain
    mov ds, ax
r_es: mov bx, 0xffff                    ; the end of the chain
    mov es, bx
r_bios:
    mov cx, 0xffff                      ; __0040H
    mov fs, cx
    mov al, [fs:0x49]                   ; the video mode in the BIOS data
    mov [es:v_mode], al
    push ds
    pop gs
    mov dx, gs
    mov [v_sel], dx
r_far:
    call 0xffff:0xffff                  ; a far pointer to segment 1, far_proc
r_imp:
    call 0xffff:0xffff                  ; KERNEL's GetVersion (3): its thunk
    mov [v_ver], ax
    lds si, [v_ptr]                     ; a far pointer in the data
    mov ax, [si]
    mov ax, 0x4c00
    int 0x21
far_proc:
    push bp
    mov bp, sp
    mov ax, ds
    mov es, ax
    pop bp
    retf
code_end:
    ; the relocations: type of the address, type of the target, the place,
    ; the target (a segment and an offset, or a module and an ordinal)
    dw 4
    db 2, 0                             ; a selector, internal: segment 2, at r_ds + 1 and r_es + 1
    dw r_ds + 1 - code_start
    db 2, 0
    dw 0
    db 5, 1                             ; an offset, KERNEL's __0040H (193): an absolute import, its value the selector
    dw r_bios + 1 - code_start
    dw 1, 193
    db 3, 0                             ; a far pointer, internal: segment 1, far_proc
    dw r_far + 1 - code_start
    db 1, 0
    dw far_proc - code_start
    db 3, 1                             ; a far pointer, KERNEL's GetVersion (3)
    dw r_imp + 1 - code_start
    dw 1, 3
    align 16, db 0

data_file equ code_file + ($ - $$)
section data follows=code vstart=0 align=16
data_start:
v_mode: db 0
    align 2, db 0
v_sel:  dw 0
v_ver:  dw 0
v_ptr:  dw v_sel, 0                     ; DS:v_sel, the selector filled at the run
    times 0x100 db 0
stack_top:
data_end:
