# One libFuzzer target per parser of device or network input, seeded from tests/fuzz/seeds/<target>/.
# To add one: <target>.cc defining LLVMFuzzerTestOneInput, a seeds/<target>/ directory, and its name below.
# USB3 Vision (descriptors, GenCP acks, manifest, leader and trailer) is to be added this way once it is merged.
set(FUZZ_SECONDS 30 CACHE STRING "Seconds each fuzz target runs under ctest")

set(FUZZ_TARGETS genapi_xml genapi_formula zip xml_url gvcp gvsp gev_server processing)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND FUZZ_TARGETS realsense playerone uvc)
endif()

set(COMMON ${PROJECT_SOURCE_DIR}/tests/common)
foreach(target ${FUZZ_TARGETS})
    add_executable(fuzz_${target} ${target}.cc ${COMMON}/helpers.cc ${COMMON}/MemoryPort.cc)
    target_link_libraries(fuzz_${target} PRIVATE kickcam -fsanitize=fuzzer)
    target_include_directories(fuzz_${target} PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/tests ${COMMON})
    set_target_properties(fuzz_${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

    set(corpus ${CMAKE_BINARY_DIR}/corpus/${target})
    file(MAKE_DIRECTORY ${corpus})
    add_test(NAME fuzz_${target}
             COMMAND fuzz_${target} -max_total_time=${FUZZ_SECONDS} -timeout=10 ${corpus} ${CMAKE_CURRENT_SOURCE_DIR}/seeds/${target}
             WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
endforeach()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(fuzz_playerone PRIVATE ${COMMON}/FakePlayerOne.cc)
    target_sources(fuzz_uvc PRIVATE ${PROJECT_SOURCE_DIR}/tests/unit/uvc/FakeBackend.cc)
endif()
