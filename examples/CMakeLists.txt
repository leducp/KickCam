foreach(example list camera server)
    add_executable(gev_${example} gev/${example}.cc)
    target_link_libraries(gev_${example} PRIVATE kickcam)
    set_target_properties(gev_${example}
        PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/examples)
endforeach()
