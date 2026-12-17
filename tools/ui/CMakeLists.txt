add_executable(kickcam_ui
    kickcam_ui.cc
    App.cc
    Calibration.cc
    CalibrationTab.cc
    Checks.cc
    Display.cc
    Features.cc
    GuiApp.cc
    Labels.cc
    LiveView.cc
    LoadPreview.cc
    Log.cc
    Pages.cc
    Picker.cc
    Pixels.cc
    Results.cc
    Session.cc
    Theme.cc
    Wizard.cc
    ${IMGUI_BACKENDS}/imgui_impl_glfw.cpp
    ${IMGUI_BACKENDS}/imgui_impl_opengl3.cpp
)
target_include_directories(kickcam_ui PRIVATE ${IMGUI_BACKENDS})
target_link_libraries(kickcam_ui PRIVATE kickcam_tools argparse::argparse imgui::imgui stb::stb glfw OpenGL::GL)
# Vendored: the Conan Center recipe lags behind the header (no settings::available()).
target_include_directories(kickcam_ui SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/vendor/portable-file-dialogs)
set_target_properties(kickcam_ui
    PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
