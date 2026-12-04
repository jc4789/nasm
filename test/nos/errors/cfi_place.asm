; nos_cfi_entry は塊を始める global のラベルの直後
        section .text
        global f:function
f:      nop
        nos_cfi_entry "f()->void"
        ret
