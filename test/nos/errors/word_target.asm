; wrt ..word の相手はインポートか道の基
        section .text
        global f:function
f:      call [rel g wrt ..word]
        ret
        global g:function
g:      ret
