idf_component_register(
    SRCS "main.c" "thermostat.c" "control.c" "settings.c" "relays.c" "dht22.c"
         "wifi_mgr.c" "web.c" "mqtt_link.c" "status_json.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "index.html"
    PRIV_REQUIRES esp_driver_gpio esp_timer esp_wifi esp_netif esp_event esp_http_server
                  app_update nvs_flash mqtt json mbedtls esp_app_format
)
