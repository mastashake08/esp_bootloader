idf_component_register(
    SRCS
        "src/app_switcher.cpp"
        "src/ble_transfer.cpp"
        "src/guard.cpp"
        "src/installer.cpp"
        "src/transfer_session.cpp"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
    REQUIRES app_update esp_partition
    PRIV_REQUIRES bootloader_support bt esp_app_format esp_hw_support esp_system)
