idf_component_register(
    SRCS
        "main.c"
        "usb_midi_dev.c"
        "uac2_nux_host.c"
        "dsp_pitch_engine.c"
        "link_sdio_host.c"
    INCLUDE_DIRS "." "../common"
)
