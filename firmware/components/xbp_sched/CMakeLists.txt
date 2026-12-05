# B3 (N6): local schedules and brewing history. Portable C++; built by the host tests too.
idf_component_register(SRCS "src/sched.cpp" "src/sched_auto.cpp"
                       INCLUDE_DIRS "include"
                       REQUIRES xbp_library xbp_core)
