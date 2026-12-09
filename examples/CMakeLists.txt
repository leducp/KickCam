set(EXAMPLES camera gev/list gev/server)

foreach(example ${EXAMPLES})
    string(REPLACE "/" "_" name ${example})
    add_executable(${name} ${example}.cc)
    target_link_libraries(${name} PRIVATE kickcam)
    set_target_properties(${name}
        PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/examples)
endforeach()
