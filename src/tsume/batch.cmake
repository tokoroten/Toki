# toki-batch: the same engine without usi.cpp, behind JSON lines (docs: src/tsume/README.md).
get_target_property(TOKI_SOURCES toki SOURCES)
list(REMOVE_ITEM TOKI_SOURCES src/usi.cpp)
add_executable(toki-batch src/tsume/batch.cpp src/tsume/session.cpp src/tsume/tree.cpp src/tsume/escapes.cpp src/tsume/flaws.cpp src/tsume/route.cpp src/idle.cpp src/check_depth.cpp ${TOKI_SOURCES})
foreach(property COMPILE_FEATURES COMPILE_OPTIONS LINK_LIBRARIES LINK_OPTIONS)
    get_target_property(value toki ${property})
    if(value)
        set_target_properties(toki-batch PROPERTIES ${property} "${value}")
    endif()
endforeach()
execute_process(COMMAND git describe --always --dirty --abbrev=8
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                OUTPUT_VARIABLE TOKI_ENGINE_ID OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT TOKI_ENGINE_ID)
    set(TOKI_ENGINE_ID unknown)
endif()
# The failures of the search on purpose.
add_executable(toki-faults EXCLUDE_FROM_ALL tests/tsume/faults.cpp src/tsume/session.cpp src/tsume/tree.cpp src/tsume/escapes.cpp src/tsume/flaws.cpp src/tsume/route.cpp src/idle.cpp src/check_depth.cpp ${TOKI_SOURCES})
target_compile_definitions(toki-faults PRIVATE TOKI_FAULTS)
target_compile_features(toki-faults PRIVATE cxx_std_20)
target_compile_options(toki-faults PRIVATE -mavx2 -mbmi2)
target_compile_definitions(toki-batch PRIVATE TOKI_ENGINE_ID="${TOKI_ENGINE_ID}")
if(BUILD_TESTING OR NOT DEFINED BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME tsume_batch COMMAND "${Python3_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/tests/tsume/test_batch.py" $<TARGET_FILE:toki-batch>)
    endif()
endif()
