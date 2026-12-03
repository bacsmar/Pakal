# BackendIncludesTests: the check of cmake/CheckBackendIncludes.cmake, on a small tree of its own. Each library a game or
# a genre must not include is caught, under each spelling the engine's include folders allow (dear-imgui/ as well as
# imgui/), and an include of the engine's own abstractions passes.
#
# Run as a script: cmake -DPAKAL_ROOT=<the engine's folder> -DWORK=<an empty folder> -P tests/BackendIncludesTests.cmake
cmake_minimum_required(VERSION 3.21)

if(NOT PAKAL_ROOT OR NOT WORK)
    message(FATAL_ERROR "BackendIncludesTests: PAKAL_ROOT and WORK must be set")
endif()

set(failures 0)

# runs the check on a tree whose only source includes 'header'; 'leak' says whether it must fail
function(expect header leak)
    file(REMOVE_RECURSE "${WORK}")
    file(MAKE_DIRECTORY "${WORK}/game_genres/sample")
    file(WRITE "${WORK}/game_genres/sample/Sample.cpp" "#include <${header}>\nint sample() { return 0; }\n")
    execute_process(COMMAND ${CMAKE_COMMAND} -DPAKAL_ROOT=${WORK} -P ${PAKAL_ROOT}/cmake/CheckBackendIncludes.cmake
        RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
    if(leak AND result EQUAL 0)
        message(STATUS "FAIL ${header}: not caught")
        math(EXPR failures "${failures} + 1")
    elseif(NOT leak AND NOT result EQUAL 0)
        message(STATUS "FAIL ${header}: refused, but it is the engine's own")
        math(EXPR failures "${failures} + 1")
    else()
        message(STATUS "ok   ${header}")
    endif()
    set(failures ${failures} PARENT_SCOPE)
endfunction()

expect("bgfx/bgfx.h" TRUE)
expect("bx/math.h" TRUE)
expect("RmlUi/Core.h" TRUE)
expect("SFML/Window.hpp" TRUE)
expect("imgui/imgui.h" TRUE)
expect("dear-imgui/imgui.h" TRUE)
expect("box2D/Box2DPhysicsSystem.h" TRUE)
expect("box2D/PhysicsWorld2D.h" FALSE)
expect("GraphicsSystem.h" FALSE)

file(REMOVE_RECURSE "${WORK}")
if(failures GREATER 0)
    message(FATAL_ERROR "BackendIncludesTests: ${failures} failed")
endif()
