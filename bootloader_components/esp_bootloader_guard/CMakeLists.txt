idf_component_register(
    SRCS "guard.c"
    PRIV_INCLUDE_DIRS "../../include"
    PRIV_REQUIRES bootloader bootloader_support esp_rom soc spi_flash)
