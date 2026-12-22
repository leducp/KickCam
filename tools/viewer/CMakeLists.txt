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
