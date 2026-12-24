;;
;;  Copyright (C) 2026 mxvisor
;;
;;  Permission is hereby granted, free of charge, to any person obtaining a copy of
;;  this software and associated documentation files (the "Software"), to deal in
;;  the Software without restriction, including without limitation the rights
;;  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
;;  copies of the Software, and to permit persons to whom the Software is
;;  furnished to do so, subject to the following conditions:
;;
;;  The above copyright notice and this permission notice shall be included in all
;;  copies or substantial portions of the Software.
;;
;;  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
;;  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
;;  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
;;


; What Watcom's C library does in a PE: a call that returns the address of the
; table after another call (PC-get), and the test of an import's slot.
; check_watcom.py checks SR's output.

bits 32
global _start
extern __imp__ExitProcess@4

section .text
_start:
    nop                     ; replaced: pe_watcom.replacements
    cmp dword [__imp__ExitProcess@4], 0
    je no_import
    push dword 0
    push dword 0
    call wrapper
    inc eax
no_import:
    call wrapper_c
    dec eax
    ; not PC-get: the callee takes its own return address, and code follows
    push dword 0
    call thunk_a
    inc ecx
    ret

wrapper:
    call thunk
table:
    dd 0xa1b2c3d4
    dd _start
    dd 0xe5f60718
thunk:
    pop edi
    ret 8

wrapper_c:
    call thunk_c
    dd 0x99aabbcc
thunk_c:
    pop ebx
    ret

thunk_a:
    pop esi
    add esp, 4
    jmp esi
