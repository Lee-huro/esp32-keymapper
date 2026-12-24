idf_component_register(SRCS "main.c" "usb.c" "applink.c" "web.c" "usbid.c" INCLUDE_DIRS "."
                       REQUIRES kmlink mapper esp_driver_uart esp_timer nvs_flash esp_wifi esp_netif esp_event esp_http_server esp_driver_gpio esp_driver_rmt bootloader_support mbedtls json
                       EMBED_TXTFILES "../web/CHY.html" "../web/profile.js" "../web/hand.js")   # 網頁是素色背景（和 APP 2.5 一樣），不再內嵌牆紙
