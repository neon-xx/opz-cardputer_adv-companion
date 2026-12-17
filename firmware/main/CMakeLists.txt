idf_component_register(SRCS "app_main.cpp"
                       REQUIRES board opz_core opz_ui ble_midi_central
                       PRIV_REQUIRES esp_driver_gpio esp_driver_i2c esp_driver_uart usb esp_timer esp_partition esp_rom)

if(IDF_TARGET STREQUAL "esp32c6" AND OPZ_C6_REPLAY)
  target_compile_definitions(${COMPONENT_LIB} PRIVATE OPZ_C6_REPLAY=1)
  target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../../tests/fixtures/statesync-vector-opz.hex" TEXT)
endif()
