# Recipe engine (N3): record codec, search keys, the flash store with power-cut recovery, the Rev 3 migration.
# Portable C++ (no LVGL, no ESP-IDF APIs except PSRAM allocation); built by the host tests too.
idf_component_register(SRCS "src/record_codec.cpp" "src/search_key.cpp" "src/library_store.cpp"
                            "src/posix_fs.cpp" "src/ram_fs.cpp" "src/json_reader.cpp" "src/rev3_import.cpp" "src/recipe_check.cpp" "src/fresh_storage.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES xbp_core xbp_text)
