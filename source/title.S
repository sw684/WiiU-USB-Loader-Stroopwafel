@ The loader's title folder in one file (title.pack, made by the app's tools/make-title.py). The Makefile sets TITLE_PACK.
.section .rodata.title_pack, "a"
.align 4
.global gTitlePack, gTitlePackEnd
.hidden gTitlePack, gTitlePackEnd
gTitlePack:
    .incbin TITLE_PACK
gTitlePackEnd:
