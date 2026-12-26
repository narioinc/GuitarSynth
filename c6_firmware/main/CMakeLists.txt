idf_component_register(
    SRCS "main.c" "rtp_midi.c" "ble_midi.c"
    INCLUDE_DIRS "." "../../common"
    EMBED_TXTFILES "webui.html"
)
