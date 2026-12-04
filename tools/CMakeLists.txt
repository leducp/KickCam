add_executable(kickcam_dump kickcam_dump.cc)
target_link_libraries(kickcam_dump PRIVATE kickcam argparse::argparse)
set_target_properties(kickcam_dump
    PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
