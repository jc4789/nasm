; x87 の命令は誤り
        section .text
        global f:function
f:      fld st0
        ret
