add_library(kickcam_tools STATIC common/find_device.cc)
target_include_directories(kickcam_tools PUBLIC common)
target_link_libraries(kickcam_tools PUBLIC kickcam)

if(BUILD_TOOLS)
    add_executable(kickcam_dump kickcam_dump.cc)
    target_link_libraries(kickcam_dump PRIVATE kickcam_tools argparse::argparse)
    set_target_properties(kickcam_dump
        PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(kickcam_bridge kickcam_bridge.cc bridge/Serving.cc)
        target_include_directories(kickcam_bridge PRIVATE bridge)
        target_link_libraries(kickcam_bridge PRIVATE kickcam_tools)
        set_target_properties(kickcam_bridge
            PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
    endif()
endif()

if(BUILD_VIEWER)
    add_subdirectory(viewer)
endif()
