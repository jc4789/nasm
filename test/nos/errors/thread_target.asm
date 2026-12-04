; ..thread の相手はスレッドごとのデータの名前
        section .data
        global x
x:      dq 0
        section .rodata
        global y
y:      dd x wrt ..thread
