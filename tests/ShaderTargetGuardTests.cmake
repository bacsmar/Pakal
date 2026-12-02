# ShaderTargetGuardTests: every use of the PakalShaders target in the engine's CMakeLists.txt sits where that target
# exists. PakalShaders is made only when shaderc is found; a use outside if(... TARGET PakalShaders ...) stops configure
# on a machine without it (CMP0046), as HexTilingTests' add_dependencies did.
#
# Run as a script: cmake -DCMAKE_LISTS=<the engine's CMakeLists.txt> -P tests/ShaderTargetGuardTests.cmake
cmake_minimum_required(VERSION 3.21)

if(NOT CMAKE_LISTS OR NOT EXISTS "${CMAKE_LISTS}")
    message(FATAL_ERROR "ShaderTargetGuardTests: CMAKE_LISTS is not set or does not exist")
endif()

file(STRINGS "${CMAKE_LISTS}" lines)
# one entry per open if(): 1 when the block guards PakalShaders (its condition names TARGET PakalShaders, or the block
# makes the target), 0 otherwise; an else()/elseif() branch never guards
set(stack "")
set(unguarded "")
set(uses 0)
foreach(line IN LISTS lines)
    string(STRIP "${line}" code)
    if(code MATCHES "^#")
        continue()
    endif()
    if(code MATCHES "^if[ \t]*\\(")
        if(code MATCHES "TARGET[ \t]+PakalShaders")
            list(APPEND stack 1)
        else()
            list(APPEND stack 0)
        endif()
    elseif(code MATCHES "^(else|elseif)[ \t]*\\(")
        list(POP_BACK stack)
        list(APPEND stack 0)
    elseif(code MATCHES "^endif[ \t]*\\(")
        list(POP_BACK stack)
    elseif(code MATCHES "add_custom_target[ \t]*\\([ \t]*PakalShaders[ \t]")
        list(POP_BACK stack)
        list(APPEND stack 1)
    elseif(code MATCHES "PakalShaders" AND NOT code MATCHES "PAKAL_SHADER")
        math(EXPR uses "${uses} + 1")
        if(NOT "1" IN_LIST stack)
            list(APPEND unguarded "  ${code}")
        endif()
    endif()
endforeach()

if(uses EQUAL 0)
    message(FATAL_ERROR "ShaderTargetGuardTests: no use of PakalShaders found in ${CMAKE_LISTS} (has the target moved?)")
endif()
if(unguarded)
    list(JOIN unguarded "\n" text)
    message(FATAL_ERROR "PakalShaders used where it may not exist (wrap it in if(TARGET PakalShaders)):\n${text}")
endif()
message(STATUS "PakalShaders: ${uses} uses, each where the target exists")
