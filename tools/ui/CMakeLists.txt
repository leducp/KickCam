set(EMBEDDED_FILES
    ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/DejaVuSans.ttf
    ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/DejaVuSansMono.ttf
)
set(EMBEDDED_CC ${CMAKE_CURRENT_BINARY_DIR}/embedded.cc)
add_custom_command(
    OUTPUT ${EMBEDDED_CC}
    COMMAND ${CMAKE_COMMAND} -DOUTPUT=${EMBEDDED_CC} "-DFILES=${EMBEDDED_FILES}" -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${EMBEDDED_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    VERBATIM)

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
    ${EMBEDDED_CC}
    ${IMGUI_BACKENDS}/imgui_impl_glfw.cpp
    ${IMGUI_BACKENDS}/imgui_impl_opengl3.cpp
)
target_include_directories(kickcam_ui PRIVATE ${IMGUI_BACKENDS} ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(kickcam_ui PRIVATE kickcam_tools argparse::argparse imgui::imgui stb::stb glfw OpenGL::GL)
# Vendored: the Conan Center recipe lags behind the header (no settings::available()).
target_include_directories(kickcam_ui SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/vendor/portable-file-dialogs)
set_target_properties(kickcam_ui
    PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
