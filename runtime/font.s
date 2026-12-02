// the menu's font (tools/font.py)
    .section .rodata.nx2_font, "a", %progbits
    .balign 8
    .global nx2_font
nx2_font:
    .incbin "font.bin"
    .global nx2_extfont, nx2_extfont_end
    .balign 16
nx2_extfont:
    .incbin "extfont.ttf"
nx2_extfont_end:
