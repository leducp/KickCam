find_package(Threads REQUIRED)

add_library(kickcam_test_common OBJECT
    common/allocations.cc
    common/CameraHelpers.cc
    common/FakeTransfers.cc
    common/FakeU3v.cc
    common/helpers.cc
    common/MemoryPort.cc
    common/StoppableThread.cc
    common/ZipWriter.cc
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(kickcam_test_common PRIVATE common/FakePlayerOne.cc common/FakeTouptek.cc)
endif()
target_link_libraries(kickcam_test_common PUBLIC kickcam GTest::gmock_main Threads::Threads ZLIB::ZLIB)
target_include_directories(kickcam_test_common PUBLIC ${PROJECT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/common
                           ${PROJECT_SOURCE_DIR}/tools/common)

add_executable(kickcam_unit
    unit/version-t.cc
    unit/ChunkedReads-t.cc
    unit/Discovery-t.cc
    unit/Acquisition-t.cc
    unit/BufferQueue-t.cc
    unit/Requests-t.cc
    unit/Control-t.cc
    unit/Error-t.cc
    unit/GencpStatus-t.cc
    unit/Parameters-t.cc
    unit/Readiness-t.cc
    unit/Stream-t.cc
    unit/Text-t.cc
    unit/VirtualDevice-t.cc
    unit/VirtualRegisters-t.cc
    unit/bytes-t.cc
    unit/Xml-t.cc
    unit/Zip-t.cc
    unit/fake/Device-t.cc
    unit/fake/Netpbm-t.cc
    unit/fake/Scene-t.cc
    unit/genapi/helpers.cc
    unit/genapi/Formula-t.cc
    unit/genapi/Number-t.cc
    unit/genapi/Node-t.cc
    unit/genapi/NodeMap-t.cc
    unit/genapi/Nodes-t.cc
    unit/genapi/Parser-t.cc
    unit/genapi/RegisterNodes-t.cc
    unit/genapi/SwissKnifeNodes-t.cc
    unit/gev/Address-t.cc
    unit/gev/Gvcp-t.cc
    unit/gev/Gvsp-t.cc
    unit/gev/Jpeg-t.cc
    unit/gev/Register32-t.cc
    unit/gev/ServedXml-t.cc
    unit/gev/ServingChecks-t.cc
    unit/processing/Auto-t.cc
    unit/processing/ColorChecker-t.cc
    unit/processing/Demosaic-t.cc
    unit/processing/Format-t.cc
    unit/processing/Selector-t.cc
    unit/processing/Statistics-t.cc
    unit/processing/Step-t.cc
    unit/u3v/Block-t.cc
    unit/u3v/Control-t.cc
    unit/u3v/Descriptors-t.cc
    unit/u3v/Device-t.cc
    unit/u3v/Gencp-t.cc
    unit/u3v/Manifest-t.cc
    unit/u3v/Plan-t.cc
    unit/uvc/FakeBackend.cc
    unit/uvc/helpers.cc
    unit/uvc/Description-t.cc
    unit/uvc/Registers-t.cc
    unit/ui/Calibration-t.cc
    unit/ui/Checks-t.cc
    unit/ui/Labels-t.cc
    unit/ui/LoadPreview-t.cc
    unit/ui/Log-t.cc
    unit/ui/Pixels-t.cc
    unit/ui/Results-t.cc
    unit/ui/Wizard-t.cc
    ${PROJECT_SOURCE_DIR}/tools/ui/Calibration.cc
    ${PROJECT_SOURCE_DIR}/tools/ui/Checks.cc
    ${PROJECT_SOURCE_DIR}/tools/ui/Labels.cc
    ${PROJECT_SOURCE_DIR}/tools/ui/LoadPreview.cc
    ${PROJECT_SOURCE_DIR}/tools/ui/Log.cc
    ${PROJECT_SOURCE_DIR}/tools/ui/Pixels.cc
    ${PROJECT_SOURCE_DIR}/tools/ui/Results.cc
    ${PROJECT_SOURCE_DIR}/tools/ui/Wizard.cc
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(kickcam_unit PRIVATE
        unit/Camera-t.cc
        unit/playerone/helpers.cc
        unit/playerone/Framing-t.cc
        unit/playerone/Program-t.cc
        unit/playerone/Registers-t.cc
        unit/playerone/VendorRequests-t.cc
        unit/playerone/Settings-t.cc
        unit/touptek/helpers.cc
        unit/touptek/Program-t.cc
        unit/touptek/Registers-t.cc
        unit/touptek/VendorRequests-t.cc
        unit/touptek/Settings-t.cc
        unit/realsense/FakeMonitor.cc
        unit/realsense/FakeXu.cc
        unit/realsense/Features-t.cc
        unit/realsense/Metadata-t.cc
        unit/realsense/Monitor-t.cc
        unit/realsense/Role-t.cc
        unit/realsense/Source-t.cc
        unit/realsense/Stream-t.cc
        unit/realsense/Tables-t.cc
        unit/realsense/Xu-t.cc
        unit/realsense/XuControls-t.cc
        unit/SysfsAttribute-t.cc
        unit/uvc/v4l2/FakeDriver.cc
        unit/uvc/v4l2/Mapping-t.cc
        unit/uvc/v4l2/Stream-t.cc
        unit/uvc/v4l2/Sysfs-t.cc
        unit/bridge/Options-t.cc
        unit/CameraBackends-t.cc
        ${PROJECT_SOURCE_DIR}/tools/bridge/Options.cc
    )
endif()
if(ENABLE_JPEG)
    target_sources(kickcam_unit PRIVATE unit/processing/Jpeg-t.cc)
    target_link_libraries(kickcam_unit PRIVATE libjpeg-turbo::turbojpeg-static)
endif()
# Every public header in one translation unit: two headers that clash fail the build.
file(GLOB_RECURSE PUBLIC_HEADERS CONFIGURE_DEPENDS RELATIVE ${PROJECT_SOURCE_DIR}/include ${PROJECT_SOURCE_DIR}/include/kickcam/*.h)
list(TRANSFORM PUBLIC_HEADERS REPLACE "(.+)" "#include \"\\1\"\n")
string(JOIN "" PUBLIC_INCLUDES ${PUBLIC_HEADERS})
file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/headers-t.cc CONTENT "${PUBLIC_INCLUDES}")
target_sources(kickcam_unit PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/headers-t.cc)
target_link_libraries(kickcam_unit PRIVATE kickcam_test_common)
target_include_directories(kickcam_unit PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/unit ${PROJECT_SOURCE_DIR}/tools/ui ${PROJECT_SOURCE_DIR}/tools/bridge)
set_target_properties(kickcam_unit
    PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_test(NAME kickcam COMMAND kickcam_unit WORKING_DIRECTORY ${CMAKE_BINARY_DIR})

add_executable(kickcam_benchmark benchmark/demosaic.cc)
target_link_libraries(kickcam_benchmark PRIVATE kickcam Threads::Threads)
set_target_properties(kickcam_benchmark
    PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

add_executable(kickcam_integration
    integration/Camera-t.cc
    integration/genapi/NodeMap-t.cc
    integration/gev/FakeDevice.cc
    integration/gev/Camera-t.cc
    integration/gev/Device-t.cc
    integration/gev/Discovery-t.cc
    integration/gev/Sender-t.cc
    integration/gev/Server-t.cc
    integration/gev/Socket-t.cc
    integration/gev/Stream-t.cc
    integration/gev/Xml-t.cc
    integration/u3v/Stream-t.cc
    unit/genapi/helpers.cc
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(kickcam_integration PRIVATE
        integration/gev/Bridge-t.cc
        integration/gev/Serving-t.cc
        integration/playerone/Stream-t.cc
        integration/touptek/Stream-t.cc
        integration/realsense/Camera-t.cc
        integration/uvc/Camera-t.cc
        integration/uvc/Stream-t.cc
    )
endif()
# Mesa llvmpipe can run the Vulkan tests without a GPU.
if(BUILD_VULKAN)
    target_sources(kickcam_integration PRIVATE integration/processing/Selector-t.cc integration/processing/VulkanDemosaic-t.cc
                   common/Surface.cc)
    target_compile_definitions(kickcam_unit PRIVATE KICKCAM_VULKAN)

    add_executable(kickcam_benchmark_vulkan benchmark/vulkan.cc common/Surface.cc)
    target_link_libraries(kickcam_benchmark_vulkan PRIVATE kickcam Threads::Threads)
    target_include_directories(kickcam_benchmark_vulkan PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    set_target_properties(kickcam_benchmark_vulkan
        PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

    # Jetson's NvBufSurface (nvidia-l4t-jetson-multimedia-api) gives the dma-buf test and benchmark a real dma-buf.
    find_path(NVBUFSURFACE_INCLUDE_DIR nvbufsurface.h PATHS /usr/src/jetson_multimedia_api/include)
    find_library(NVBUFSURFACE_LIBRARY nvbufsurface PATHS /usr/lib/aarch64-linux-gnu/nvidia)
    if(NVBUFSURFACE_INCLUDE_DIR AND NVBUFSURFACE_LIBRARY)
        foreach(target kickcam_integration kickcam_benchmark_vulkan)
            target_include_directories(${target} PRIVATE ${NVBUFSURFACE_INCLUDE_DIR})
            target_link_libraries(${target} PRIVATE ${NVBUFSURFACE_LIBRARY})
            target_compile_definitions(${target} PRIVATE KICKCAM_NVBUFSURFACE)
        endforeach()
    endif()
else()
    target_sources(kickcam_unit PRIVATE unit/processing/VulkanUnavailable-t.cc)
endif()
target_link_libraries(kickcam_integration PRIVATE kickcam_test_common)
set_target_properties(kickcam_integration
    PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_test(NAME kickcam_integration COMMAND kickcam_integration WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
