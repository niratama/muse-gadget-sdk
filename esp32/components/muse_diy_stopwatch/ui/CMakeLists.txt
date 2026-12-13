# museStopWatch: device-side services and UI on top of the muse component:
# SoftAP and the Web settings page (msw_net), QR pages, side chats, Japanese
# text fallback (msw_text), memory monitor (msw_mem), stopwatch.doc (msw_doc).
set(srcs)
set(embed)
set(embed_txt)
if(CONFIG_MUSE_ENABLED AND NOT CONFIG_MUSE_UI_FREEINK)
    set(srcs "msw_net.c" "msw_text.c" "msw_side.c" "msw_mem.c" "msw_doc.c" "msw_time.c")
    set(embed "msw_web.html")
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
