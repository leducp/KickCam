add_executable(kickcam_unit
    unit/version-t.cc
    unit/Error-t.cc
    unit/bytes-t.cc
    unit/genapi/helpers.cc
    unit/genapi/Formula-t.cc
    unit/genapi/Node-t.cc
    unit/genapi/Nodes-t.cc
    unit/genapi/Parser-t.cc
    unit/genapi/RegisterNodes-t.cc
    unit/genapi/SwissKnifeNodes-t.cc
    unit/gev/Address-t.cc
    unit/gev/Gvcp-t.cc
)
target_link_libraries(kickcam_unit PRIVATE kickcam GTest::gmock_main)
target_include_directories(kickcam_unit PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(kickcam_unit
    PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_test(NAME kickcam COMMAND kickcam_unit WORKING_DIRECTORY ${CMAKE_BINARY_DIR})

# Real sockets on loopback, threads and timeouts.
find_package(Threads REQUIRED)
add_executable(kickcam_integration
    integration/gev/FakeDevice.cc
    integration/gev/Device-t.cc
    integration/gev/Discovery-t.cc
)
target_link_libraries(kickcam_integration PRIVATE kickcam GTest::gmock_main Threads::Threads)
target_include_directories(kickcam_integration PRIVATE ${PROJECT_SOURCE_DIR}/src)
set_target_properties(kickcam_integration
    PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_test(NAME kickcam_integration COMMAND kickcam_integration WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
