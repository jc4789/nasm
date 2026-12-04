; 巻き戻し：nos_unwind と、スコープ・場所・節の表
        section .text
        global fn:function
fn:
        push rbp
        mov rbp, rsp
        push rbx
        sub rsp, 8
.body:
        call other
.after:
        add rsp, 8
        pop rbx
        pop rbp
        ret
.landing:
        xor eax, eax
        jmp .after
.end:
        nos_unwind fn.body, fn.after, rbp, 16, scope, rbp, 2, rbx, 3
        nos_unwind fn.landing, fn.end, rbp, 16, 0, rbp, 2, rbx, 3

        global leaf:function
leaf:
        sub rsp, 24
.call:
        call other
.done:
        add rsp, 24
        ret
        nos_unwind leaf.call, leaf.done, rsp, 32, 0

        extern other:function

        section .rodata
        global scope
scope:
        nos_unwind_scope matcher, .sites, 1, .clauses, 2, stop
.sites:
        nos_unwind_site fn.body, fn.after, fn.landing, 0, 2
.clauses:
        nos_unwind_clause catch, 1, type_word
        nos_unwind_clause cleanup, 0, 0

        section .data
        global matcher
matcher:
        dq match_fn
type_word:
        dq 0

        section .text
        global match_fn:function
match_fn:
        ret
