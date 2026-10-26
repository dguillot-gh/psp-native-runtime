set(PSP_BRINGUP_GENERATED_DIR "" CACHE PATH
    "Local directory containing the generated C++ corpus for the diagnostic title")
if(NOT IS_DIRECTORY "${PSP_BRINGUP_GENERATED_DIR}")
    message(FATAL_ERROR "Set PSP_BRINGUP_GENERATED_DIR to a generated --auto corpus")
endif()

file(GLOB PSP_BRINGUP_UNITS CONFIGURE_DEPENDS
    "${PSP_BRINGUP_GENERATED_DIR}/generated_unit_*.cpp")
if(NOT PSP_BRINGUP_UNITS OR NOT EXISTS "${PSP_BRINGUP_GENERATED_DIR}/generated_registry.cpp")
    message(FATAL_ERROR "Generated corpus is incomplete in ${PSP_BRINGUP_GENERATED_DIR}")
endif()

add_executable(PSPBringup
    host/main.cpp
    "${PSP_BRINGUP_GENERATED_DIR}/generated_registry.cpp"
    ${PSP_BRINGUP_UNITS})
target_link_libraries(PSPBringup PRIVATE psprecomp_core)
target_include_directories(PSPBringup PRIVATE "${PSP_BRINGUP_GENERATED_DIR}")
if(MSVC)
    set_source_files_properties("${PSP_BRINGUP_GENERATED_DIR}/generated_registry.cpp" ${PSP_BRINGUP_UNITS}
        PROPERTIES COMPILE_OPTIONS "/Od;/Ob0;/bigobj;/GL-")
else()
    set_source_files_properties("${PSP_BRINGUP_GENERATED_DIR}/generated_registry.cpp" ${PSP_BRINGUP_UNITS}
        PROPERTIES COMPILE_OPTIONS "-O0;-g0")
endif()
