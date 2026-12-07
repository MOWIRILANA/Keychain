idf_component_register(
    SRCS
        "main.c"
        "eye.c"
        "imu.c"
        "app_config.c"
        "ota_updater.c"
        "wifi_manager.c"
        "web_server.c"
    INCLUDE_DIRS
        "."
        "../lib"
        "${CMAKE_CURRENT_BINARY_DIR}"
)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/web_ui.html"
)

file(READ "${CMAKE_CURRENT_LIST_DIR}/web_ui.html" WEB_UI_HTML)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/web_ui.h"
     "static const char web_ui_html[] = R\"rawliteral(${WEB_UI_HTML})rawliteral\";\n")
