# B4 (N5b): the xBloom account (protocol, three-way sync). Portable C++; built by the host tests too.
idf_component_register(SRCS "src/account_codec.cpp" "src/account.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES xbp_library)
