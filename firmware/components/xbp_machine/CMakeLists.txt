# Portable C++ (no ESP-IDF, no BLE stack); built by the host tests too. The NimBLE transport comes separately.
set(srcs "src/machine_wire.cpp" "src/machine_ctl.cpp" "src/manual.cpp" "src/water_run.cpp")
idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS "include"
                       REQUIRES xbp_library)
