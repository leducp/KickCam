find_package(imgui REQUIRED CONFIG)
find_package(OpenGL REQUIRED)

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

add_executable(kickcam_viewer
    kickcam_viewer.cc
    Log.cc
    Picker.cc
    Settings.cc
    ../ui/Calibration.cc
    ../ui/Display.cc
    ../ui/GuiApp.cc
    ../ui/Labels.cc
    ../ui/Pixels.cc
    ${IMGUI_BACKENDS}/imgui_impl_glfw.cpp
    ${IMGUI_BACKENDS}/imgui_impl_opengl3.cpp
)
target_include_directories(kickcam_viewer PRIVATE ${IMGUI_BACKENDS} ../ui)
target_link_libraries(kickcam_viewer PRIVATE kickcam_tools argparse::argparse imgui::imgui glfw OpenGL::GL)
# Vendored: the Conan Center recipe lags behind the header (no settings::available()).
target_include_directories(kickcam_viewer SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/vendor/portable-file-dialogs)
set_target_properties(kickcam_viewer
    PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
