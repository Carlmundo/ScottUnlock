option casemap:none
EXTERN ResolveWinmmExport:PROC
EXTERN winmmFunctions:QWORD
.code
LazyForward PROC FRAME
    sub rsp, 88h
    .allocstack 88h
    .endprolog
    mov [rsp+20h], rcx
    mov [rsp+28h], rdx
    mov [rsp+30h], r8
    mov [rsp+38h], r9
    movdqu [rsp+40h], xmm0
    movdqu [rsp+50h], xmm1
    movdqu [rsp+60h], xmm2
    movdqu [rsp+70h], xmm3
    mov ecx, r10d
    call ResolveWinmmExport
    mov rcx, [rsp+20h]
    mov rdx, [rsp+28h]
    mov r8, [rsp+30h]
    mov r9, [rsp+38h]
    movdqu xmm0, [rsp+40h]
    movdqu xmm1, [rsp+50h]
    movdqu xmm2, [rsp+60h]
    movdqu xmm3, [rsp+70h]
    add rsp, 88h
    jmp rax
LazyForward ENDP

ForwardExport MACRO index
    LOCAL ready
    Forward&index PROC
        mov rax, qword ptr [winmmFunctions + 8 * index]
        test rax, rax
        jnz ready
        mov r10d, index
        jmp LazyForward
    ready:
        jmp rax
    Forward&index ENDP
ENDM

; winmm.def assigns these numbered stubs to the entries in WinmmExports.
stubIndex = 0
REPEAT 181
    ForwardExport %stubIndex
    stubIndex = stubIndex + 1
ENDM
END
