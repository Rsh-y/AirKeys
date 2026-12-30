idf_component_register(SRCS "main.c" INCLUDE_DIRS "." REQUIRES esp_event nvs_flash esp_netif app_update input_engine usb_hid net_input net macro_engine joltwallet__littlefs)
littlefs_create_partition_image(littlefs "${CMAKE_CURRENT_LIST_DIR}/../littlefs_image" FLASH_IN_PROJECT)
