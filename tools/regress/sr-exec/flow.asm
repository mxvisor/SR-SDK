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


; sr-exec's flow test (flow.c runs it): control flow that one instruction does
; not show. fN is called by _start in order; flow.c calls the procedure of fN
; with registers and checks eax and edx.
; - f0, f3, f5: the flags a callee leaves, read after the call (ZF, CF; a
;   callee that tail-jumps into another);
; - f7, f8: a callee that leaves the caller's flags as they were (on every
;   path, on one of them);
; - f9, f10: a switch whose cases read the flags of a compare before its jump
;   through the table (in the data; in the code, indexed from 1);
; - f1, f2, f4, f6: the jump tables of MSVC's memcpy and memmove in the code:
;   indexed from 1 (the displacement inside the instruction before the table),
;   by a negative index from the end (code right after the table, or the next
;   table), from 0; the data before them starts at an address that is not a
;   multiple of 4.

bits 32
extern __imp__ExitProcess@4
global _start

section .text
_start:
    call f0
    call f1
    call f2
    call f3
    call f4
    call f5
    call f6
    call f7
    call f8
    call f9
    call f10
    push 0
    call [__imp__ExitProcess@4]

f0: cmp eax, ebx                    ; eax = (ecx == 7), not (eax == ebx)
    call h1
    setz al
    movzx eax, al
    ret
f3: call h2                         ; eax = (ecx == 0 or ecx < 3)
    setc al
    movzx eax, al
    ret
f5: cmp eax, ebx                    ; eax = (ecx != 7)
    call h3
    setnz al
    movzx eax, al
    ret
h1: cmp ecx, 7
    ret
h2: test ecx, ecx
    jz .z
    cmp ecx, 3
    ret
.z: stc
    ret
h3: mov edx, 1
    jmp h1                          ; its rets are those of h1
f7: cmp eax, ebx                    ; eax = (eax == ebx)
    call p1
    setz al
    movzx eax, al
    ret
f8: cmp eax, ebx                    ; eax = (ecx == 0 ? eax == ebx : ecx == 7)
    call p2
    setz al
    movzx eax, al
    ret
p1: push eax                        ; no flag is written
    mov eax, 3
    pop eax
    ret
p2: jecxz .r                        ; ecx == 0: the flags of the caller
    cmp ecx, 7
.r: ret

f9: cmp ecx, 2                      ; eax = ecx 0: eax == ebx, 1: eax < ebx, 2: 7, else 0
    ja S9
    cmp eax, ebx
    jmp [ecx*4+SwVec]
f10: cmp ecx, 3                     ; eax = ecx 1: eax == ebx, 2: eax < ebx, 3: 7, else 0
    ja S9
    jecxz S9
    cmp eax, ebx
    jmp [ecx*4+SwVec1-4]
    align 4
SwVec1: dd S0, S1, S2
S0: setz al
    movzx eax, al
    ret
S1: setc al
    movzx eax, al
    ret
S2: mov eax, 7
    ret
S9: xor eax, eax
    ret

f2: jmp [ecx*4+DownVec+28]          ; ecx -7..0: eax += -ecx
f4: jmp [ecx*4+UnwVec]              ; ecx 0..7: edx += ecx
f1: jmp [eax*4+LeadUpVec-4]         ; eax 1..3: eax = 10 + eax
    align 4
LeadUpVec: dd L1, L2, L3
DownVec: dd D7, D6, D5, D4, D3, D2, D1, D0
UnwVec: dd U0, U1, U2, U3, U4, U5, U6, U7
L1: mov eax, 11
    ret
L2: mov eax, 12
    ret
L3: mov eax, 13
    ret
D7: inc eax
D6: inc eax
D5: inc eax
D4: inc eax
D3: inc eax
D2: inc eax
D1: inc eax
D0: ret
U7: inc edx
U6: inc edx
U5: inc edx
U4: inc edx
U3: inc edx
U2: inc edx
U1: inc edx
U0: ret
f6: jmp [ecx*4+TrailVec+16]         ; ecx -4..-1: eax += -1 - ecx
    align 4
TrailVec: dd T3, T2, T1, T0
T3: inc eax
T2: inc eax
T1: inc eax
T0: ret

section .data
SwVec: dd S0, S1, S2
var: times 64 db 0
