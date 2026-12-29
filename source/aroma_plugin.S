@ The Aroma plugin (WiiUUSBLoader.wps), for the app to fetch and hand to Aroma. The Makefile sets AROMA_PLUGIN.
.section .rodata.aroma_plugin, "a"
.align 4
.global gAromaPlugin, gAromaPluginEnd
.hidden gAromaPlugin, gAromaPluginEnd
gAromaPlugin:
    .incbin AROMA_PLUGIN
gAromaPluginEnd:
