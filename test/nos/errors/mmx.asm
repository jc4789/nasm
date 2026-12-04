; MMX の命令は誤り
        section .text
        global f:function
f:      paddb mm0, mm1
        ret
