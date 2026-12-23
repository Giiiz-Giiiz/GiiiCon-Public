# Built into the firmware as a builtin app; host builds use the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(SRCS "main.c" PRIV_REQUIRES sdk)
endif()
