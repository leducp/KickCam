find_package(imgui REQUIRED CONFIG)
find_package(OpenGL REQUIRED)

find_package(glfw3 3.3 QUIET)
if(NOT glfw3_FOUND)
    message(STATUS "GLFW not installed: fetching it")
    # The Conan glfw recipe pulls xorg/system, which asks for dozens of X11 -dev packages GLFW does not use.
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

add_executable(kickcam_viewer
    kickcam_viewer.cc
    Bayer.cc
    Display.cc
    GuiApp.cc
    Labels.cc
    Picker.cc
    Pixels.cc
    ${IMGUI_BACKENDS}/imgui_impl_glfw.cpp
    ${IMGUI_BACKENDS}/imgui_impl_opengl3.cpp
)
target_include_directories(kickcam_viewer PRIVATE ${IMGUI_BACKENDS})
target_link_libraries(kickcam_viewer PRIVATE kickcam_tools argparse::argparse imgui::imgui glfw OpenGL::GL)
if(BUILD_VULKAN)
    target_compile_definitions(kickcam_viewer PRIVATE KICKCAM_VULKAN)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(libjpeg-turbo REQUIRED CONFIG)
    target_sources(kickcam_viewer PRIVATE Jpeg.cc)
    target_link_libraries(kickcam_viewer PRIVATE libjpeg-turbo::turbojpeg-static)
else()
    target_sources(kickcam_viewer PRIVATE JpegUnavailable.cc)
endif()
set_target_properties(kickcam_viewer
    PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
