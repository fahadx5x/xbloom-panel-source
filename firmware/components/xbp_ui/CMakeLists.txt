# UI (N2). The generated fonts (firmware/fonts-private, private, never committed) are compiled in when present;
# without them the UI falls back to LVGL's Montserrat and still builds.
set(fonts_dir ${CMAKE_CURRENT_LIST_DIR}/../../fonts-private)
file(GLOB font_srcs ${fonts_dir}/*.c)
idf_component_register(SRCS "src/ui.cpp" "src/theme.cpp" "src/demo.cpp" "src/font_hook.cpp" ${font_srcs}
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "src"
                       REQUIRES lvgl__lvgl xbp_library  # ui.hpp names lib::Recipe (the save hook)
                       PRIV_REQUIRES xbp_text)
if(font_srcs)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE XBP_HAVE_FONTS=1)
  message(STATUS "xbp_ui: private fonts found (${fonts_dir})")
else()
  message(STATUS "xbp_ui: private fonts not found, using Montserrat")
endif()
