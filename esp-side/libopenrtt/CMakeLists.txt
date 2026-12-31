if(IDF_TARGET STREQUAL "esp32s3")
    set(source "esp32s3.c")
else()
    set(source "libopenrtt.c")
endif()

idf_component_register(SRCS "${source}"
                    INCLUDE_DIRS "include"
                    REQUIRES "esp_wifi")

if(IDF_TARGET STREQUAL "esp32s3")
    # ppTask calls this symbol directly instead of dispatching via pp_wdev_funcs.
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=lmacProcessTxComplete")
endif()
