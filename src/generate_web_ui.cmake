if(NOT DEFINED INPUT_FILE OR NOT DEFINED OUTPUT_FILE)
    message(FATAL_ERROR "INPUT_FILE and OUTPUT_FILE are required")
endif()

file(READ "${INPUT_FILE}" WEB_UI_HTML)
file(WRITE "${OUTPUT_FILE}"
    "static const char web_ui_html[] = R\"rawliteral(${WEB_UI_HTML})rawliteral\";\n"
)
