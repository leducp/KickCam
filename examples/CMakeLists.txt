set(EXAMPLES gev/list gev/camera gev/server gev/receive)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND EXAMPLES uvc/camera)
endif()

foreach(example ${EXAMPLES})
    string(REPLACE "/" "_" name ${example})
    add_executable(${name} ${example}.cc)
    target_link_libraries(${name} PRIVATE kickcam)
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/tools/common)
    set_target_properties(${name}
        PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/examples)
endforeach()
