; 巻き戻しの記録が保たないレジスター
        section .text
        global f:function
f:      call f
.e:
        nos_unwind f, f.e, rsp, 8, 0, rax, 2
