; 名前と印：global・extern・static、function・data・thread・export・gate・repeatable・import=・optional・forward=、大きさ、$"…"
        section .text
        global plain
plain:  ret

        global fn:function export
fn:     ret

        global gt:function export gate
gt:     ret

        global once:function repeatable
once:   ret

        global sized:function (sized.end - sized)
sized:  nop
        nop
.end:

        static helper:function
helper: ret

        global $"N!名前 空白":function export
$"N!名前 空白":
        call [rel imp wrt ..word]
        call [rel opt wrt ..word]
        call helper
        call elsewhere
        call $"外の 名前"
        lea rax, [rel $"N!名前 空白"]
        ret

        global fwd:forward="other.NLIB"
        extern imp:function import=core.NLIB
        extern opt:function import="core.NLIB" optional
        extern elsewhere:function
        extern unused
        extern $"外の 名前":function import=core.NLIB

        section .tbss
        global tls:thread
tls:    resq 1
