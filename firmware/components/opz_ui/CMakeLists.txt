# Glue: compiles the portable ui/ sources in place (no copies).
# No CONFIGURE_DEPENDS (not allowed in the requirements pass): run `idf.py reconfigure` after adding files.
get_filename_component(OPZ_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
file(GLOB_RECURSE OPZ_UI_SRCS "${OPZ_ROOT}/ui/src/*.cpp")
idf_component_register(SRCS ${OPZ_UI_SRCS}
                       INCLUDE_DIRS "${OPZ_ROOT}/ui/include"
                       PRIV_INCLUDE_DIRS "${OPZ_ROOT}/ui/src"
                       REQUIRES opz_core)
if(IDF_TARGET STREQUAL "esp32c6" OR CONFIG_OPZ_BOARD_CARDPUTER_ADV)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE OPZ_SOFT_FLOAT_RENDERER=1)
endif()
if(CONFIG_OPZ_BOARD_CARDPUTER_ADV)
  # The XIAO's layout at 75%: 240x135 shows a 480x270 layout at 1/2 (the XIAO's 320x170 shows 480x255 at 2/3).
  target_compile_definitions(${COMPONENT_LIB} PRIVATE OPZ_RENDER_SCALE_NUM=1 OPZ_RENDER_SCALE_DEN=2)
endif()
