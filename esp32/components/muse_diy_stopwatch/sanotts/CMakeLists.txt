# museStopWatch (exp/lexibit-yomi): native flash-mmap LexiBit-Yomi Fast + distilled chibi-tts.
set(U "${CMAKE_CURRENT_LIST_DIR}/upstream")

set(LEXIBIT_SRCS
    "lexibit/lexibit_lexicon.cpp"
    "lexibit/lexibit_wfst.cpp"
    "lexibit/lexibit_lattice.cpp"
    "lexibit/lexibit_network.cpp"
    "lexibit/lexibit_crf.cpp"
    "lexibit/lexibit_engine.cpp"
)

idf_component_register(
    SRCS "${U}/saan_pcm.c"
         "chibi/chibi_tts.cpp"
         "en_words/msw_en_words.c"
         ${LEXIBIT_SRCS}
         "msw_tts.c"
    INCLUDE_DIRS "${U}" "chibi" "en_words" "lexibit" "."
    PRIV_REQUIRES esp_partition esp_timer spi_flash muse nvs_flash
)

set_source_files_properties("chibi/chibi_tts.cpp" ${LEXIBIT_SRCS}
    PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math;-fno-math-errno")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-parameter -Wno-sign-compare)

# msw_tts_console() replaces a weak stub in the muse component; make the linker take it.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u msw_tts_console")

esptool_py_flash_to_partition(flash "lexibit_data" "${CMAKE_CURRENT_LIST_DIR}/model/lexibit-fast-msw.bin")
esptool_py_flash_to_partition(flash "chibi_model" "${CMAKE_CURRENT_LIST_DIR}/model/chibi-yamato-distill.bin")
