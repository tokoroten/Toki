# toki-batch: the same engine without usi.cpp, behind JSON lines (docs: src/tsume/README.md).
get_target_property(TOKI_SOURCES toki SOURCES)
list(REMOVE_ITEM TOKI_SOURCES src/usi.cpp)
add_executable(toki-batch src/tsume/batch.cpp src/tsume/session.cpp ${TOKI_SOURCES})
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
target_compile_definitions(toki-batch PRIVATE TOKI_ENGINE_ID="${TOKI_ENGINE_ID}")
