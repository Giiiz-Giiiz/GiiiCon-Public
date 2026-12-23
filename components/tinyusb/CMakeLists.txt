# Builds the vendored TinyUSB subset (third_party/tinyusb, unmodified) for the USB OTG transport
# of the companion protocol (#20). Empty unless CONFIG_GIII_USB_TRANSPORT_TINYUSB is set, so the
# default USB-Serial/JTAG builds carry none of it.
if(ESP_PLATFORM)
    set(tu "${CMAKE_CURRENT_LIST_DIR}/../../third_party/tinyusb/src")
    if(CONFIG_GIII_USB_TRANSPORT_TINYUSB)
        idf_component_register(
            SRCS "${tu}/tusb.c" "${tu}/common/tusb_fifo.c" "${tu}/device/usbd.c"
                 "${tu}/device/usbd_control.c" "${tu}/class/cdc/cdc_device.c"
                 "${tu}/class/msc/msc_device.c"
                 "${tu}/class/hid/hid_device.c" "${tu}/class/midi/midi_device.c" "${tu}/portable/synopsys/dwc2/dcd_dwc2.c"
                 "${tu}/portable/synopsys/dwc2/dwc2_common.c"
            INCLUDE_DIRS "include" "${tu}"
            PRIV_REQUIRES freertos esp_hw_support soc)
        target_compile_definitions(${COMPONENT_LIB} PUBLIC CFG_TUSB_MCU=OPT_MCU_ESP32S3
                                                           CFG_TUSB_OS=OPT_OS_FREERTOS)
        target_compile_options(${COMPONENT_LIB} PRIVATE -w) # third-party code: warnings are upstream's
    else()
        idf_component_register()
    endif()
endif()
