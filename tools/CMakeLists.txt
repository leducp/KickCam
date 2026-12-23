add_library(kickcam_tools INTERFACE)
target_include_directories(kickcam_tools INTERFACE common)
target_link_libraries(kickcam_tools INTERFACE kickcam)

if(BUILD_TOOLS)
    add_executable(kickcam_dump kickcam_dump.cc)
    target_link_libraries(kickcam_dump PRIVATE kickcam_tools argparse::argparse)
    set_target_properties(kickcam_dump
        PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

    add_executable(kickcam_receive kickcam_receive.cc)
    target_link_libraries(kickcam_receive PRIVATE kickcam_tools argparse::argparse)
    set_target_properties(kickcam_receive
        PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_executable(kickcam_bridge kickcam_bridge.cc bridge/Options.cc)
        target_include_directories(kickcam_bridge PRIVATE bridge)
        target_link_libraries(kickcam_bridge PRIVATE kickcam_tools)
        set_target_properties(kickcam_bridge
            PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
    endif()
endif()

if(BUILD_VIEWER)
    find_package(imgui REQUIRED CONFIG)
    find_package(stb REQUIRED CONFIG)
    find_package(OpenGL REQUIRED)
    find_package(Threads REQUIRED)

    find_package(glfw3 3.3 QUIET)
    if(NOT glfw3_FOUND)
        message(STATUS "GLFW not installed: fetching it")
        include(FetchContent)
        set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_TESTS    OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_DOCS     OFF CACHE BOOL "" FORCE)
        set(GLFW_INSTALL        OFF CACHE BOOL "" FORCE)
        set(GLFW_BUILD_WAYLAND  OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(glfw
            GIT_REPOSITORY https://github.com/glfw/glfw.git
            GIT_TAG        3.4
        )
        FetchContent_MakeAvailable(glfw)
        target_compile_options(glfw PRIVATE -w)
    endif()

    # Copied from the imgui package by conan/conanfile.py.
    set(IMGUI_BACKENDS ${CMAKE_BINARY_DIR}/imgui_backends)

    add_subdirectory(ui)
endif()
