idf_component_register(
    SRCS
        "main.c"
        "usb_midi_dev.c"
        "uac2_nux_host.c"
        "dsp_pitch_engine.c"
        "dsp_poly_engine.c"
        "midi_fx.c"
        "link_sdio_host.c"
        "c6_sdio_flasher.c"
    INCLUDE_DIRS "." "../common"
)
