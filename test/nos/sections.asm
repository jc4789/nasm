; section：名前の接頭辞で決まる種類、書いた種類、align=、keep、attached="…"（docs/nos.md の 5.6）
        section .text
        global f:function
f:      ret

        section .text.hot align=64
        global g:function
g:      ret

        section .rodata
        global k
k:      dq 1, 2

        section .data
        global d
d:      dd 7

        section .bss
        global z
z:      resq 4

        section .tdata
        global t
t:      dq 5

        section .tbss
        global tz
tz:     resb 16

        section mine constant align=16 keep
        global m
m:      db "keep me"

        section scratch zero
        global s
s:      resb 32

        section meta attached="nocturne.test"
        db 1, 2, 3

        section own unwind
        dq g wrt ..image, 1, 0, 8, 0, 0, 0, 0, 0, 0
