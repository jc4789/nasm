; nos_assumes の外の機能
        section .text
        global f:function
f:      vaddps zmm0, zmm1, zmm2
        ret
        nos_assumes f, "avx512bw"
