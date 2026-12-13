# museStopWatch: device-side services and UI on top of the muse component
# (msw_doc, msw_mem, msw_side, msw_time; Web settings/QR/Japanese UI added in Phase 5).
set(srcs)
set(embed)
set(embed_txt)
if(CONFIG_MUSE_ENABLED AND NOT CONFIG_MUSE_UI_FREEINK)
    set(srcs "msw_side.c" "msw_mem.c" "msw_doc.c" "msw_time.c")
    set(embed_txt "../docs/stopwatch_guide.md")
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "."
    EMBED_FILES ${embed}
    EMBED_TXTFILES ${embed_txt}
    WHOLE_ARCHIVE
    REQUIRES muse
    PRIV_REQUIRES esp_http_server esp_wifi esp_netif esp_event lwip nvs_flash esp_timer esp_pm
)
