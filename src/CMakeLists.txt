idf_component_register(
    SRCS
        "main.c"
        "eye.c"
        "imu.c"
        "app_config.c"
        "ota_updater.c"
        "wifi_manager.c"
        "web_server.c"
    EMBED_FILES
        "welcome.wav"
    INCLUDE_DIRS
        "."
        "../lib"
        "${CMAKE_CURRENT_BINARY_DIR}"
    PRIV_REQUIRES
        esp_adc
)

set(WEB_UI_HEADER "${CMAKE_CURRENT_BINARY_DIR}/web_ui.h")
add_custom_command(
    OUTPUT "${WEB_UI_HEADER}"
    COMMAND "${CMAKE_COMMAND}"
        "-DINPUT_FILE=${CMAKE_CURRENT_LIST_DIR}/web_ui.html"
        "-DOUTPUT_FILE=${WEB_UI_HEADER}"
        -P "${CMAKE_CURRENT_LIST_DIR}/generate_web_ui.cmake"
    DEPENDS
        "${CMAKE_CURRENT_LIST_DIR}/web_ui.html"
        "${CMAKE_CURRENT_LIST_DIR}/generate_web_ui.cmake"
    VERBATIM
)
set_source_files_properties("${WEB_UI_HEADER}" PROPERTIES GENERATED TRUE)
target_sources(${COMPONENT_LIB} PRIVATE "${WEB_UI_HEADER}")
set_source_files_properties(
    "${CMAKE_CURRENT_LIST_DIR}/web_server.c"
    PROPERTIES OBJECT_DEPENDS "${WEB_UI_HEADER}"
)
