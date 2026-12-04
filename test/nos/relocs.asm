; 書き換えの項の九つの種類（docs/nos.md の 5.6 の表）
        section .text
        global code:function
code:
        call target                             ; RELATIVE32
        jmp target                              ; RELATIVE32
        jz target                               ; RELATIVE32
        lea rax, [rel datum]                    ; RELATIVE32
        call [rel imp wrt ..word]               ; WORD_RELATIVE32
        mov rcx, [rel imp wrt ..word]           ; WORD_RELATIVE32
        mov rdx, [rel ..thread_index]           ; THREAD_INDEX_RELATIVE32
        mov eax, [fs:tvar wrt ..thread_direct]  ; THREAD_DIRECT32
        lea rsi, [rel greeting]                 ; RELATIVE32：global の無い塊の先頭の名前 .nos.chunk.N
        ret

        global target:function
target: ret

        section .rodata
        global datum
datum:
        dd target - $                           ; RELATIVE32
        dq target - $                           ; RELATIVE64
        dq target wrt ..image                   ; IMAGE64
        dd tvar wrt ..thread                    ; THREAD32
        dd 0
        dq tvar wrt ..thread                    ; THREAD64

        section .data
        global pointers
pointers:
        dq target                               ; ABSOLUTE64
        dq imp                                  ; ABSOLUTE64（インポートの語）
        dq datum + 8                            ; ABSOLUTE64、加数

        section .tdata
        global tvar
tvar:   dq 0

        extern imp:function import=core.NLIB

        section .rodata.str
greeting:
        db "hello", 0
