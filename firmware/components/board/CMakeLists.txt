# The RM67162 driver comes from the component registry and is only needed by the Waveshare AMOLED board.
# The Cardputer build turns the component manager off (IDF_COMPONENT_MANAGER=0), so it must not require it.
set(board_priv_requires)
if(NOT CONFIG_OPZ_BOARD_CARDPUTER_ADV AND NOT "$ENV{IDF_COMPONENT_MANAGER}" STREQUAL "0")
  list(APPEND board_priv_requires espressif__esp_lcd_sh8601)
endif()
idf_component_register(SRCS "display.c" "battery.c"
                       INCLUDE_DIRS "include"
                       REQUIRES esp_lcd driver esp_driver_ledc esp_adc esp_timer
                       PRIV_REQUIRES ${board_priv_requires})
