; 前向きの CFI：nos_cfi_entry、nos_cfi_check、__?nos_cfi?__
        section .text
        global callee:function export
callee:
        nos_cfi_entry "f(i64)->i64"
        mov rax, rdi
        ret

        align 16
        global aligned:function
aligned:
        nos_cfi_entry "f()->void"
        ret

        global caller:function
caller:
        lea rax, [rel callee]
        nos_cfi_check rax, "f(i64)->i64"
        call rax
        mov rax, __?nos_cfi?__("f(i64)->i64")
        ret

        section .rodata
        global id
id:     dq __?nos_cfi?__("f()->void")
