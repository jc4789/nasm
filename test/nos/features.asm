; 機能の名前：テンプレートの旗から。下限の名前は書かない。nos_assumes、nos_path、nos_table、nos_branch_targets
        section .text
        global base_only:function
base_only:
        vpaddd ymm0, ymm1, ymm2         ; AVX2 は下限
        addps xmm0, xmm1                ; VEX の形を持たないレガシー SSE
        fxsave [rsp]
        crc32 eax, ecx
        ret

        global wide:function
wide:
        vpaddd zmm0, zmm1, zmm2
        vpdpbusd zmm0, zmm1, zmm2
        kmovq k1, rax
        ret

        global apx:function
apx:
        mov r16, r17
        add r18, r19, r20
        ret

        global x87:function
x87:
        fld st0                         ; fpu
        fcomi st0, st1                  ; fpu。cmov は下限
        fisttp dword [rsp]              ; fpu。sse3 は下限
        ret

        global wait_prefix:function
wait_prefix:
        wait                            ; 前置だけの行。fpu
        ret

        global mmx:function
mmx:
        emms                            ; mmx
        pavgb mm0, mm1                  ; mmx。sse は下限
        paddq mm0, mm1                  ; mmx。sse2 は下限
        movdq2q mm0, xmm1               ; mmx。sse2 は下限
        pabsb mm0, mm1                  ; mmx。ssse3 は下限
        ret

        global amd3dnow:function
amd3dnow:
        pfadd mm0, mm1                  ; 3dnow
        femms                           ; 3dnow
        ret

        global amd3dnowext:function
amd3dnowext:
        pswapd mm0, mm1                 ; 3dnowext だけ
        ret

        global prefetches:function
prefetches:
        prefetch [rsp]                  ; intel64 は下限
        prefetchw [rsp]
        prefetchwt1 [rsp]
        ret

        global fast_call:function
fast_call:
        sysenter                        ; sep
        sysexit
        ret

        global assumed:function
assumed:
        vaddps zmm0, zmm1, zmm2
        ret
        nos_assumes assumed, "avx512f"

        global kernel:function
kernel:
        vpaddq ymm0, ymm1, ymm2
        ret

        global kernel_v4:function
kernel_v4:
        vpaddq zmm0, zmm1, zmm2
        ret
        nos_path kernel, kernel_v4, "avx512f, avx512bw, tune:znver5"

        global kernel_zen:function
kernel_zen:
        vpaddq zmm0, zmm1, zmm2
        ret
        nos_path kernel, kernel_zen, "avx512f,cpu:znver5,cpu:znver4"

        global caller:function
caller:
        call [rel kernel wrt ..word]
        ret

        nos_branch_targets

        section .rodata
        global constructors
constructors:
        dq kernel wrt ..image
        dq wide wrt ..image
        nos_table constructors, "constructors"
