# B7 (N8): software update, the checks (release reply, manifest, version rule, image check). Portable C++; built by
# the host tests too.
idf_component_register(SRCS "src/ota.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES xbp_library)
