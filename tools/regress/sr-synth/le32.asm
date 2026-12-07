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


; A 32-bit DOS program as an LE executable of DOS/4G (made by nasm -f bin, the
; header by hand): a code object, a data object and a stack object, the fixups
; of 32-bit offsets (source type 7, 32-bit target).  The code holds the forms
; SR takes the operand of a fixup from: an instruction with two of them (the
; displacement and the immediate), a jump table in the data object, a push of
; a code address, a write of an 8-bit high register to an absolute address.

CODE_BASE equ 0x10000
DATA_BASE equ 0x20000
STACK_BASE equ 0x30000
PAGE equ 0x1000

bits 32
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
    dd le - mz                          ; e_lfanew
    times 0x80 - ($ - mz) db 0

le:
    db 'LE', 0, 0                       ; signature, byte and word order
    dd 0                                ; format level
    dw 2, 1                             ; CPU (386), OS (OS/2: DOS/4G's)
    dd 0                                ; module version
    dd 0x200                            ; module flags
    dd 2                                ; pages
    dd 1, start - CODE_BASE             ; EIP object, EIP
    dd 3, PAGE                          ; ESP object, ESP
    dd PAGE                             ; page size
    dd PAGE                             ; bytes on the last page
    dd fixrec_end - fixpage, 0          ; fixup section size, checksum
    dd fixpage - objtab, 0              ; loader section size, checksum
    dd objtab - le                      ; object table
    dd 3                                ; objects
    dd pagemap - le                     ; object page map
    dd 0                                ; iterated pages
    dd 0, 0                             ; resource table, entries
    dd resname - le                     ; resident names
    dd entrytab - le                    ; entry table
    dd 0, 0                             ; module directives, entries
    dd fixpage - le                     ; fixup page table
    dd fixrec - le                      ; fixup record table
    dd fixrec_end - le, 0               ; import modules, entries
    dd fixrec_end - le                  ; import procedures
    dd 0                                ; per-page checksums
    dd PAGE                             ; data pages (from the start of the file)
    dd 0                                ; preload pages
    dd 0, 0, 0                          ; non-resident names, length, checksum
    dd 2                                ; automatic data object
    dd 0, 0                             ; debug info, length
    dd 0, 0                             ; instance pages (preload, demand)
    dd 0                                ; heap size

objtab:     ; virtual size, base, flags, first page (1-based), pages, reserved
    dd code_end - CODE_BASE, CODE_BASE, 0x2045, 1, 1, 0      ; readable, executable, preloaded, big
    dd data_end - DATA_BASE, DATA_BASE, 0x2043, 2, 1, 0      ; readable, writable
    dd PAGE, STACK_BASE, 0x2043, 3, 0, 0                     ; the stack: no pages in the file
pagemap:
    db 0, 0, 1, 0
    db 0, 0, 2, 0
resname:
    db 4, 'LE32', 0, 0
entrytab:
    db 0

fixpage:    ; the offset of each page's records (the code page, the data page), and their end
    dd fixrec_code - fixrec, fixrec_data - fixrec, fixrec_end - fixrec
fixrec:
%macro FIX 3    ; place (offset in its page), target object, target offset: a 32-bit offset
    db 7, 0x10
    dw %1
    db %2
    dd %3
%endmacro
fixrec_code:
    FIX f1 + 2 - CODE_BASE, 2, v_count - DATA_BASE
    FIX f2 + 2 - CODE_BASE, 2, v_ptr - DATA_BASE
    FIX f2 + 6 - CODE_BASE, 2, v_buf - DATA_BASE
    FIX f3 + 3 - CODE_BASE, 2, jtab - DATA_BASE
    FIX f4 + 1 - CODE_BASE, 1, handler - CODE_BASE
    FIX f5 + 1 - CODE_BASE, 2, v_ptr - DATA_BASE
    FIX f6 + 2 - CODE_BASE, 2, v_byte - DATA_BASE
    FIX f7 + 2 - CODE_BASE, 2, v_ptr - DATA_BASE
fixrec_data:
    FIX jtab - DATA_BASE, 1, case0 - CODE_BASE
    FIX jtab + 4 - DATA_BASE, 1, case1 - CODE_BASE
    FIX jtab + 8 - DATA_BASE, 1, case2 - CODE_BASE
    FIX v_ptr - DATA_BASE, 2, v_buf - DATA_BASE
fixrec_end:
    times PAGE - ($ - mz) db 0

section code start=PAGE vstart=CODE_BASE
start:
f1: inc dword [v_count]
f2: mov dword [v_ptr], v_buf            ; two fixups: the displacement and the immediate
    mov eax, [v_count]
    and eax, 3
    cmp eax, 2
    ja done
f3: jmp [jtab + eax*4]                  ; a jump table in the data object
done:
f4: push handler                        ; a code address as data
    pop ebx
    call ebx
f5: mov esi, v_ptr
    mov esi, [esi]
    mov ah, [esi]
f6: mov [v_byte], ah                    ; an 8-bit high register to an absolute address
    movzx ecx, ah
    mov ax, cx                          ; 66: 16-bit
    push ax
    pop dx
f7: mov edi, [v_ptr]
    mov ecx, 4
    rep stosd
    mov ax, 0x4c00
    int 0x21
case0:
    mov eax, 10
    jmp done
case1:
    mov eax, 20
    jmp done
case2:
    mov eax, 30
    jmp done
handler:
    inc eax
    ret
code_end:
    times PAGE - ($ - $$) db 0

section data start=2*PAGE vstart=DATA_BASE
jtab:   dd case0, case1, case2
v_count: dd 0
v_ptr:  dd v_buf
v_byte: db 0
    align 4, db 0
v_buf:  times 16 dd 0
data_end:
    times PAGE - ($ - $$) db 0
