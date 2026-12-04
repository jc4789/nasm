; 3DNow! の命令は誤り
        section .text
        global f:function
f:      pfadd mm0, mm1
        ret
