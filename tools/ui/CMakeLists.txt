set(FONTS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts)
# Copied from the packages by conan/conanfile.py.
set(LICENCES_DIR ${CMAKE_BINARY_DIR}/licences)
set(EMBEDDED_FONTS
    "DejaVuSans.ttf=${FONTS_DIR}/DejaVuSans.ttf"
    "DejaVuSansMono.ttf=${FONTS_DIR}/DejaVuSansMono.ttf"
)
set(EMBEDDED_LICENCES
    "argparse=${LICENCES_DIR}/argparse/LICENSE"
    "Dear ImGui=${LICENCES_DIR}/imgui/LICENSE.txt"
    "DejaVu fonts=${FONTS_DIR}/LICENSE"
    "portable-file-dialogs=${PROJECT_SOURCE_DIR}/vendor/portable-file-dialogs/COPYING"
    "stb=${LICENCES_DIR}/stb/LICENSE"
    "TinyXML-2=${LICENCES_DIR}/tinyxml2/LICENSE.txt"
    "zlib=${LICENCES_DIR}/zlib/LICENSE"
)
if(ENABLE_JPEG)
    list(APPEND EMBEDDED_LICENCES
        "libjpeg-turbo=${LICENCES_DIR}/libjpeg-turbo/LICENSE.md"
        "libjpeg (IJG)=${LICENCES_DIR}/libjpeg-turbo/README.ijg")
endif()
# An installed GLFW is not part of the binary.
if(NOT glfw3_FOUND)
    list(APPEND EMBEDDED_LICENCES "GLFW=${glfw_SOURCE_DIR}/LICENSE.md")
endif()
list(SORT EMBEDDED_LICENCES CASE INSENSITIVE)
list(PREPEND EMBEDDED_LICENCES "KickCam=${PROJECT_SOURCE_DIR}/LICENSE")
set(EMBEDDED_PATHS ${EMBEDDED_FONTS} ${EMBEDDED_LICENCES})
list(TRANSFORM EMBEDDED_PATHS REPLACE "^[^=]*=" "")
set(EMBEDDED_CC ${CMAKE_CURRENT_BINARY_DIR}/embedded.cc)
add_custom_command(
    OUTPUT ${EMBEDDED_CC}
    COMMAND ${CMAKE_COMMAND} -DOUTPUT=${EMBEDDED_CC} "-DFONTS=${EMBEDDED_FONTS}" "-DLICENCES=${EMBEDDED_LICENCES}"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${EMBEDDED_PATHS} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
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
target_link_libraries(kickcam_ui PRIVATE kickcam_tools argparse::argparse imgui::imgui stb::stb glfw OpenGL::GL Threads::Threads)
# Vendored: the Conan Center recipe lags behind the header (no settings::available()).
target_include_directories(kickcam_ui SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/vendor/portable-file-dialogs)
set_target_properties(kickcam_ui
    PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
