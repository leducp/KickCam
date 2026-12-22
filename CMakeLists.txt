cmake_minimum_required(VERSION 3.20)
project(kickcam LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Find conan-generated CMake package configs in the build directory
list(APPEND CMAKE_FIND_ROOT_PATH ${CMAKE_BINARY_DIR})

option(BUILD_UNIT_TESTS "Build unit tests" OFF)
option(BUILD_TOOLS      "Build the command-line tools" OFF)
option(BUILD_VIEWER     "Build kickcam_ui (imgui, GLFW, OpenGL)" OFF)
option(BUILD_EXAMPLES   "Build examples" OFF)
option(BUILD_VULKAN     "Build the Vulkan processing backend (Linux)" OFF)
# libjpeg-turbo's assembly refuses the universal macOS builds.
if(APPLE)
    option(ENABLE_JPEG  "Decode JPEG frames with libjpeg-turbo" OFF)
else()
    option(ENABLE_JPEG  "Decode JPEG frames with libjpeg-turbo" ON)
endif()
option(ENABLE_TSAN      "Enable ThreadSanitizer" OFF)
option(ENABLE_ASAN      "Enable AddressSanitizer" OFF)
option(ENABLE_UBSAN     "Enable UndefinedBehaviorSanitizer" OFF)
option(ENABLE_WERROR    "Treat warnings as errors (CI)" OFF)
option(BUILD_FUZZERS    "Build the libFuzzer targets, with ASan and UBSan (clang)" OFF)
option(ENABLE_COVERAGE  "Instrument for gcov line coverage (GCC), read by scripts/coverage.sh" OFF)

add_compile_options(-Wall -Wextra)
if(ENABLE_WERROR)
    add_compile_options(-Werror)
endif()

# TSAN cannot share a process with ASAN/UBSAN runtimes; ASAN+UBSAN together is fine.
if(ENABLE_TSAN AND (ENABLE_ASAN OR ENABLE_UBSAN OR BUILD_FUZZERS))
    message(FATAL_ERROR "ENABLE_TSAN cannot be combined with ENABLE_ASAN, ENABLE_UBSAN or BUILD_FUZZERS")
endif()

if(ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -g)
    add_link_options(-fsanitize=thread)
endif()

if(ENABLE_ASAN)
    add_compile_options(-fsanitize=address -g)
    add_link_options(-fsanitize=address)
endif()

if(ENABLE_UBSAN)
    add_compile_options(-fsanitize=undefined -g)
    add_link_options(-fsanitize=undefined)
endif()

if(ENABLE_COVERAGE)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        message(FATAL_ERROR "ENABLE_COVERAGE needs GCC")
    endif()
    add_compile_options(--coverage -O0)
    add_link_options(--coverage)
endif()

# Everything gets the coverage instrumentation; only the fuzz targets link libFuzzer's main. Asserts stay on in Release.
if(BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        message(FATAL_ERROR "BUILD_FUZZERS needs clang")
    endif()
    add_compile_options(-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all -g -UNDEBUG)
    add_link_options(-fsanitize=address,undefined)
endif()

# --- Library ---
find_package(tinyxml2 REQUIRED CONFIG)
find_package(ZLIB REQUIRED CONFIG)

add_library(kickcam STATIC
    src/Acquisition.cc
    src/BufferQueue.cc
    src/Camera.cc
    src/ChunkedReads.cc
    src/Requests.cc
    src/Control.cc
    src/Parameters.cc
    src/Device.cc
    src/Discovery.cc
    src/Error.cc
    src/GencpStatus.cc
    src/Readiness.cc
    src/RegisterHelpers.cc
    src/Stream.cc
    src/System.cc
    src/Text.cc
    src/VirtualDevice.cc
    src/VirtualRegisters.cc
    src/Xml.cc
    src/Zip.cc
    src/fake/Device.cc
    src/fake/Netpbm.cc
    src/fake/Scene.cc
    src/genapi/Formula.cc
    src/genapi/NodeBase.cc
    src/genapi/NodeMap.cc
    src/genapi/Nodes.cc
    src/genapi/Number.cc
    src/genapi/Parser.cc
    src/genapi/Port.cc
    src/genapi/RegisterNodes.cc
    src/genapi/SwissKnifeNodes.cc
    src/genapi/Value.cc
    src/genapi/Variables.cc
    src/gev/Address.cc
    src/gev/Bridge.cc
    src/gev/Device.cc
    src/gev/Discovery.cc
    src/gev/Gvcp.cc
    src/gev/Gvsp.cc
    src/gev/Jpeg.cc
    src/gev/Network.cc
    src/gev/Register32.cc
    src/gev/Sender.cc
    src/gev/ServedXml.cc
    src/gev/Server.cc
    src/gev/Serving.cc
    src/gev/ServingChecks.cc
    src/gev/Socket.cc
    src/gev/Stream.cc
    src/processing/Auto.cc
    src/processing/ColorChecker.cc
    src/processing/Demosaic.cc
    src/processing/Format.cc
    src/processing/Gbtf.cc
    src/processing/Scaling.cc
    src/processing/Selector.cc
    src/processing/Statistics.cc
    src/processing/Step.cc
    src/u3v/Block.cc
    src/u3v/Control.cc
    src/u3v/Descriptors.cc
    src/u3v/Device.cc
    src/u3v/Gencp.cc
    src/u3v/Manifest.cc
    src/u3v/Plan.cc
    src/u3v/Stream.cc
    src/usb/Usb.cc
    src/uvc/Description.cc
    src/uvc/Registers.cc
)

# USB cameras are Linux-only for now.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(kickcam PRIVATE
        src/SysfsAttribute.cc
        src/playerone/Device.cc
        src/playerone/Discovery.cc
        src/playerone/Framing.cc
        src/playerone/Program.cc
        src/playerone/Registers.cc
        src/playerone/VendorRequests.cc
        src/playerone/Settings.cc
        src/playerone/Stream.cc
        src/touptek/Device.cc
        src/touptek/Discovery.cc
        src/touptek/Program.cc
        src/touptek/Registers.cc
        src/touptek/VendorRequests.cc
        src/touptek/Settings.cc
        src/touptek/Stream.cc
        src/usb/Usbfs.cc
        src/realsense/Device.cc
        src/realsense/Features.cc
        src/realsense/Metadata.cc
        src/realsense/Monitor.cc
        src/realsense/Role.cc
        src/realsense/Source.cc
        src/realsense/Stream.cc
        src/realsense/Tables.cc
        src/realsense/Xu.cc
        src/realsense/XuControls.cc
        src/u3v/Discovery.cc
        src/uvc/v4l2/Discovery.cc
        src/uvc/v4l2/Mapping.cc
        src/uvc/v4l2/Node.cc
        src/uvc/v4l2/Stream.cc
        src/uvc/v4l2/Sysfs.cc
    )
endif()

if(ENABLE_JPEG)
    find_package(libjpeg-turbo REQUIRED CONFIG)
    target_sources(kickcam PRIVATE src/processing/Jpeg.cc)
    target_link_libraries(kickcam PRIVATE libjpeg-turbo::turbojpeg-static)
    set(KICKCAM_JPEG_LIBS "-lturbojpeg")
else()
    target_sources(kickcam PRIVATE src/processing/JpegUnavailable.cc)
endif()

# The loader is opened at run time: no link to libvulkan, and no Vulkan needed on the build machine.
if(BUILD_VULKAN)
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "BUILD_VULKAN is Linux-only")
    endif()
    find_package(VulkanHeaders REQUIRED CONFIG)
    # Copied from the glslang package by conan/conanfile.py.
    find_program(GLSLANG glslang PATHS ${CMAKE_BINARY_DIR}/glslang NO_DEFAULT_PATH REQUIRED)
    set(SHADERS ${CMAKE_BINARY_DIR}/generated/shaders)
    # The probes' module declares the shader clock capability, and the walker's fp16 arithmetic and subgroup shuffles,
    # which a device without them rejects.
    add_custom_command(
        OUTPUT ${SHADERS}/demosaic.spv.h ${SHADERS}/demosaic_probes.spv.h ${SHADERS}/demosaic_walker.spv.h
        COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADERS}
        COMMAND ${GLSLANG} -V --target-env vulkan1.1 --vn DEMOSAIC_SPIRV -o ${SHADERS}/demosaic.spv.h
                ${CMAKE_CURRENT_SOURCE_DIR}/src/processing/demosaic.comp
        COMMAND ${GLSLANG} -V --target-env vulkan1.1 -DPROBES --vn DEMOSAIC_PROBES_SPIRV -o ${SHADERS}/demosaic_probes.spv.h
                ${CMAKE_CURRENT_SOURCE_DIR}/src/processing/demosaic.comp
        COMMAND ${GLSLANG} -V --target-env vulkan1.1 -DWALKER --vn DEMOSAIC_WALKER_SPIRV -o ${SHADERS}/demosaic_walker.spv.h
                ${CMAKE_CURRENT_SOURCE_DIR}/src/processing/demosaic.comp
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/processing/demosaic.comp
        VERBATIM
    )
    add_custom_command(
        OUTPUT ${SHADERS}/bayer422.spv.h ${SHADERS}/bayer422_malvar.spv.h
        COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADERS}
        COMMAND ${GLSLANG} -V --target-env vulkan1.1 --vn BAYER422_SPIRV -o ${SHADERS}/bayer422.spv.h
                ${CMAKE_CURRENT_SOURCE_DIR}/src/processing/bayer422.comp
        COMMAND ${GLSLANG} -V --target-env vulkan1.1 -DMALVAR_422 --vn BAYER422_MALVAR_SPIRV -o ${SHADERS}/bayer422_malvar.spv.h
                ${CMAKE_CURRENT_SOURCE_DIR}/src/processing/bayer422.comp
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/processing/bayer422.comp
        VERBATIM
    )
    target_sources(kickcam PRIVATE src/processing/VulkanDemosaic.cc ${SHADERS}/demosaic.spv.h ${SHADERS}/demosaic_probes.spv.h
                   ${SHADERS}/demosaic_walker.spv.h ${SHADERS}/bayer422.spv.h
                   ${SHADERS}/bayer422_malvar.spv.h)
    target_include_directories(kickcam PRIVATE ${SHADERS})
    target_link_libraries(kickcam PRIVATE $<BUILD_INTERFACE:Vulkan::Headers> ${CMAKE_DL_LIBS})
    target_compile_definitions(kickcam PRIVATE KICKCAM_VULKAN)
else()
    target_sources(kickcam PRIVATE src/processing/VulkanUnavailable.cc)
endif()

include(GNUInstallDirs)
target_include_directories(kickcam
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(kickcam PRIVATE tinyxml2::tinyxml2 ZLIB::ZLIB)
target_compile_features(kickcam PUBLIC cxx_std_23)

# The wheel folds the static library into the Python module, a shared object.
if(SKBUILD)
    set_target_properties(kickcam PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

# --- Version header (generated from git: cmake/version.cmake) ---
include(cmake/version.cmake)

# --- Install, pkg-config, find_package ---
include(cmake/install.cmake)

# --- Tests ---
if(BUILD_UNIT_TESTS)
    find_package(GTest REQUIRED CONFIG)
    enable_testing()
    add_subdirectory(tests)
endif()

# --- Fuzz targets ---
if(BUILD_FUZZERS)
    enable_testing()
    add_subdirectory(tests/fuzz)
endif()

# --- Tools ---
if(BUILD_TOOLS OR BUILD_VIEWER)
    find_package(argparse REQUIRED CONFIG)
    add_subdirectory(tools)
endif()

# --- Examples ---
if(BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

# --- Python bindings (built only when invoked via scikit-build-core) ---
if(SKBUILD)
    add_subdirectory(py_bindings)
endif()
