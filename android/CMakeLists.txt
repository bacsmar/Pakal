# Android build of Pakal and its games: for each game one shared library (libpakal_<game>.so: the engine, the game's
# module and android/main_android.cpp) that its APK's NativeActivity loads. Everything is compiled from source for
# arm64-v8a with the NDK: bx/bimg/bgfx (OpenGL ES 3), Box2D, the engine, the games and, for the games that play online,
# ENet. Dependencies from vcpkg (arm64-android): assimp, lua,
# nlohmann-json. The shaders are compiled for ESSL with the shaderc that the Windows build of bgfx made.
#
# Use android/build_apk.py: it configures this project, builds it and packs the APKs.
cmake_minimum_required(VERSION 3.22)
project(PakalAndroid LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
# A config.h for case-sensitive hosts. Not on Windows: there it would resolve to itself, since the filesystem ignores case.
if(NOT CMAKE_HOST_WIN32)
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/config.h" CONTENT "#include \"Config.h\"\n")
endif()
include_directories(${CMAKE_BINARY_DIR})

get_filename_component(PAKAL_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)
set(PAKAL_VCPKG_ANDROID ${CMAKE_BINARY_DIR}/vcpkg_installed/arm64-android CACHE PATH "vcpkg arm64-android install tree")
set(PAKAL_BOX2D_SRC "$ENV{USERPROFILE}/vcpkg/buildtrees/box2d/src/64c16f51bc-7b27809cb5.clean" CACHE PATH "Box2D 2.4.1 source (the one vcpkg extracted)")
if(CMAKE_HOST_WIN32)
    set(PAKAL_SHADERC_DEFAULT ${PAKAL_ROOT}/external/bgfx/.build/win64_vs2022/bin/shadercRelease.exe)
else()
    set(PAKAL_SHADERC_DEFAULT ${PAKAL_ROOT}/external/bgfx/.build/linux64_gcc/bin/shadercRelease)
endif()
set(PAKAL_SHADERC ${PAKAL_SHADERC_DEFAULT} CACHE FILEPATH "shaderc of bgfx (host tool)")

set(BX_DIR ${PAKAL_ROOT}/external/bx)
set(BIMG_DIR ${PAKAL_ROOT}/external/bimg)
set(BGFX_DIR ${PAKAL_ROOT}/external/bgfx)

include(${PAKAL_ROOT}/cmake/BgfxPatches.cmake)

# ---------------------------------------------------------------------------------------------------
# bx, bimg, bgfx
# ---------------------------------------------------------------------------------------------------
set(PAKAL_BGFX_DEBUG 0 CACHE STRING "1: bgfx traces (shader link errors, ...) and checks")
set(BGFX_DEFINES
    BX_CONFIG_DEBUG=${PAKAL_BGFX_DEBUG}
    BGFX_CONFIG_DEBUG=${PAKAL_BGFX_DEBUG}
    # GLES 3.1: compute shaders (the GPU particles); OpenGL ES 3.1 phones and later have it
    BGFX_CONFIG_RENDERER_OPENGLES=31
    __STDC_LIMIT_MACROS __STDC_FORMAT_MACROS __STDC_CONSTANT_MACROS)

add_library(bx STATIC ${BX_DIR}/src/amalgamated.cpp)
target_include_directories(bx PUBLIC ${BX_DIR}/include ${BX_DIR}/3rdparty)
target_compile_definitions(bx PUBLIC ${BGFX_DEFINES})

file(GLOB ASTC_SOURCES ${BIMG_DIR}/3rdparty/astc-encoder/source/*.cpp)
add_library(bimg STATIC ${BIMG_DIR}/src/image.cpp ${BIMG_DIR}/src/image_encode_wic.cpp ${ASTC_SOURCES})
target_include_directories(bimg PUBLIC ${BIMG_DIR}/include PRIVATE ${BIMG_DIR}/3rdparty/astc-encoder/include)
target_link_libraries(bimg PUBLIC bx)

# No EXR (it brings bimg's own miniz, whose names clash with the one Assimp links) and no AVIF (the dav1d decoder): the
# engine loads neither. The same switches as the desktop's bimg_decode (docs/BUILDING.md).
add_library(bimg_decode STATIC ${BIMG_DIR}/src/image_decode.cpp ${BIMG_DIR}/src/image_decode_wic.cpp)
target_include_directories(bimg_decode PRIVATE ${BIMG_DIR}/3rdparty ${BIMG_DIR}/3rdparty/tinyexr/deps)
target_compile_definitions(bimg_decode PRIVATE BIMG_CONFIG_PARSE_EXR=0 BIMG_CONFIG_PARSE_AVIF=0)
target_link_libraries(bimg_decode PUBLIC bimg)

add_library(bgfx STATIC ${BGFX_DIR}/src/amalgamated.cpp)
target_include_directories(bgfx PUBLIC ${BGFX_DIR}/include PRIVATE ${BGFX_DIR}/3rdparty ${BGFX_DIR}/3rdparty/khronos)
target_link_libraries(bgfx PUBLIC bx bimg)

# ---------------------------------------------------------------------------------------------------
# Box2D 2.4.1
# ---------------------------------------------------------------------------------------------------
file(GLOB_RECURSE BOX2D_SOURCES ${PAKAL_BOX2D_SRC}/src/*.cpp)
add_library(box2d STATIC ${BOX2D_SOURCES})
target_include_directories(box2d PUBLIC ${PAKAL_BOX2D_SRC}/include PRIVATE ${PAKAL_BOX2D_SRC}/src)

# ---------------------------------------------------------------------------------------------------
# The engine (without SFML, the Windows clock, the MCP server and the desktop player)
# ---------------------------------------------------------------------------------------------------
file(GLOB_RECURSE PAKAL_SOURCES FOLLOW_SYMLINKS
    ${PAKAL_ROOT}/source/*.cpp
    ${PAKAL_ROOT}/source/components/*.cpp
    ${PAKAL_ROOT}/source/resources/*.cpp)
file(GLOB_RECURSE PAKAL_POLY2TRI_SOURCES ${PAKAL_ROOT}/source/components/DynamicMesh/poly2tri/*.cc)
file(GLOB PAKAL_MESHOPT_SOURCES ${BGFX_DIR}/3rdparty/meshoptimizer/src/*.cpp)
set(PAKAL_IMGUI_SOURCES
    ${BGFX_DIR}/3rdparty/dear-imgui/imgui.cpp ${BGFX_DIR}/3rdparty/dear-imgui/imgui_draw.cpp
    ${BGFX_DIR}/3rdparty/dear-imgui/imgui_tables.cpp ${BGFX_DIR}/3rdparty/dear-imgui/imgui_widgets.cpp
    ${BGFX_DIR}/examples/common/imgui/imgui.cpp)
list(APPEND PAKAL_SOURCES ${PAKAL_POLY2TRI_SOURCES} ${BGFX_DIR}/examples/common/debugdraw/debugdraw.cpp ${PAKAL_MESHOPT_SOURCES}
    ${PAKAL_IMGUI_SOURCES})
# The engine's tools (source/mcp: a server on 127.0.0.1 that measures and tunes the running game, reached through adb
# forward) only in a build that asks for them (build_apk.py --tools), never in a release
option(PAKAL_ENGINE_TOOLS "The engine's MCP tools (profiling and tuning through adb forward; never a release)" OFF)
if(PAKAL_ENGINE_TOOLS)
    list(FILTER PAKAL_SOURCES EXCLUDE REGEX ".*/source/(android|win32|unix|sfml)/.*")
else()
    list(FILTER PAKAL_SOURCES EXCLUDE REGEX ".*/source/(android|win32|unix|sfml|mcp)/.*")
endif()
list(APPEND PAKAL_SOURCES ${PAKAL_ROOT}/source/unix/ClockImpl.cpp ${PAKAL_ROOT}/source/unix/HttpPostImpl.cpp)
# the core alone's default systems (the dummies) never: this engine's are in source/runtime (bgfx, Box2D; the platform
# sets its window, input and sound after them). The desktop player is in apps/player, outside source/.
list(FILTER PAKAL_SOURCES EXCLUDE REGEX ".*/source/core_only/.*")
list(FILTER PAKAL_SOURCES EXCLUDE REGEX ".*/persist/pugixml/pugixml\\.cpp$")
# the network (ENet, source/net, game_genres/topdown/net) goes only into the games that play online: a library of its own
list(FILTER PAKAL_SOURCES EXCLUDE REGEX ".*/source/net/.*")

# the TopDown genre (game_genres/topdown) the games are built on
file(GLOB_RECURSE PAKAL_GENRE_SOURCES ${PAKAL_ROOT}/game_genres/*.cpp)
# the level editor (topdown/editor) is the desktop player's
list(FILTER PAKAL_GENRE_SOURCES EXCLUDE REGEX ".*/topdown/editor/.*")
set(PAKAL_GENRE_NET_SOURCES ${PAKAL_GENRE_SOURCES})
list(FILTER PAKAL_GENRE_SOURCES EXCLUDE REGEX ".*/topdown/net/.*")
list(FILTER PAKAL_GENRE_NET_SOURCES INCLUDE REGEX ".*/topdown/net/.*")

set(PAKAL_DEFINITIONS PAKAL_STATIC_LIB PAKAL_NO_SFML PAKAL_STATIC_MODULE RMLUI_STATIC_LIB pugi=pugi_pakal p2t=p2t_pakal)
if(PAKAL_ENGINE_TOOLS)
    list(APPEND PAKAL_DEFINITIONS PAKAL_ENGINE_TOOLS)
endif()
set(PAKAL_INCLUDES
    ${PAKAL_ROOT}/source ${PAKAL_ROOT}/game_genres ${PAKAL_ROOT}/tools ${PAKAL_ROOT}/tools/level_doc ${CMAKE_CURRENT_LIST_DIR}
    ${BGFX_DIR}/examples/common ${BGFX_DIR}/3rdparty ${BGFX_DIR}/3rdparty/native_app_glue ${BGFX_DIR}/3rdparty/meshoptimizer/src
    ${BIMG_DIR}/3rdparty/tinyexr/deps/miniz
    ${PAKAL_VCPKG_ANDROID}/include)

# Assimp and what it needs
set(ASSIMP_LIBS
    ${PAKAL_VCPKG_ANDROID}/lib/libassimp.a ${PAKAL_VCPKG_ANDROID}/lib/libpugixml.a
    ${PAKAL_VCPKG_ANDROID}/lib/libkubazip.a ${PAKAL_VCPKG_ANDROID}/lib/libminizip.a
    ${PAKAL_VCPKG_ANDROID}/lib/libpoly2tri.a ${PAKAL_VCPKG_ANDROID}/lib/libpolyclipping.a
    ${PAKAL_VCPKG_ANDROID}/lib/libz.a)

# RmlUi (the game's interface) and FreeType with what it reads fonts with
set(RMLUI_LIBS
    ${PAKAL_VCPKG_ANDROID}/lib/librmlui.a ${PAKAL_VCPKG_ANDROID}/lib/libfreetype.a ${PAKAL_VCPKG_ANDROID}/lib/libpng16.a
    ${PAKAL_VCPKG_ANDROID}/lib/libbz2.a ${PAKAL_VCPKG_ANDROID}/lib/libbrotlidec.a ${PAKAL_VCPKG_ANDROID}/lib/libbrotlicommon.a)

# The engine, the genre, the level document library and the Android entry point, compiled once for every game. An object
# library: each game's library takes all of it, as the one library of before did (the linker drops nothing).
add_library(pakal_core OBJECT
    ${PAKAL_SOURCES} ${PAKAL_GENRE_SOURCES}
    ${PAKAL_ROOT}/tools/level_doc/LevelDocument.cpp
    ${PAKAL_ROOT}/tools/level_doc/LevelEditor.cpp
    ${PAKAL_ROOT}/tools/level_doc/PrefabLibrary.cpp
    ${PAKAL_ROOT}/tools/level_doc/LevelLayers.cpp
    ${PAKAL_ROOT}/tools/level_doc/LiveEditing.cpp
    ${PAKAL_ROOT}/tools/level_doc/LevelLayerEditing.cpp
    ${CMAKE_CURRENT_LIST_DIR}/main_android.cpp
    ${CMAKE_CURRENT_LIST_DIR}/SoundManagerAAudio.cpp
    ${BGFX_DIR}/3rdparty/native_app_glue/android_native_app_glue.c)
target_compile_definitions(pakal_core PRIVATE ${PAKAL_DEFINITIONS})
target_include_directories(pakal_core PRIVATE ${PAKAL_INCLUDES})
target_link_libraries(pakal_core PRIVATE bgfx bimg_decode bimg bx box2d)
# A flavor of a game (build_apk.py --flavor: a demo...): its settings are a header build_apk.py writes, pakal_flavor.h in
# PAKAL_FLAVOR_DIR, which the entry point and the games see (PAKAL_FLAVOR defined)
set(PAKAL_FLAVOR_DIR "" CACHE PATH "The folder of a flavor's pakal_flavor.h (build_apk.py --flavor); empty: no flavor")
if(PAKAL_FLAVOR_DIR)
    set_source_files_properties(${CMAKE_CURRENT_LIST_DIR}/main_android.cpp PROPERTIES
        INCLUDE_DIRECTORIES ${PAKAL_FLAVOR_DIR} COMPILE_DEFINITIONS PAKAL_FLAVOR=1)
endif()

# The network: ENet (external/enet) and the engine's and the genre's code over it
file(GLOB ENET_SOURCES ${PAKAL_ROOT}/external/enet/*.c)
add_library(pakal_net STATIC ${ENET_SOURCES}
    ${PAKAL_ROOT}/source/net/NetHost.cpp ${PAKAL_ROOT}/source/net/LanDiscovery.cpp ${PAKAL_GENRE_NET_SOURCES})
target_compile_definitions(pakal_net PRIVATE ${PAKAL_DEFINITIONS}
    HAS_GETADDRINFO HAS_GETNAMEINFO HAS_INET_PTON HAS_INET_NTOP HAS_MSGHDR_FLAGS HAS_SOCKLEN_T HAS_FCNTL HAS_POLL)
target_include_directories(pakal_net PUBLIC ${PAKAL_ROOT}/external/enet/include PRIVATE ${PAKAL_INCLUDES})
target_link_libraries(pakal_net PRIVATE box2d)

# A game: the engine and its module in one shared library (lib<name>.so), the one its APK's NativeActivity loads
function(pakal_game name module_dir)
    add_library(${name} SHARED $<TARGET_OBJECTS:pakal_core> ${ARGN})
    target_compile_definitions(${name} PRIVATE ${PAKAL_DEFINITIONS})
    target_include_directories(${name} PRIVATE ${PAKAL_INCLUDES} ${module_dir})
    if(PAKAL_FLAVOR_DIR)
        target_include_directories(${name} PRIVATE ${PAKAL_FLAVOR_DIR})
        target_compile_definitions(${name} PRIVATE PAKAL_FLAVOR=1)
    endif()
    target_link_libraries(${name} PRIVATE
        bgfx bimg_decode bimg bx box2d
        ${PAKAL_VCPKG_ANDROID}/lib/liblua.a ${RMLUI_LIBS} ${ASSIMP_LIBS}
        android log aaudio EGL GLESv3 dl)
    # native_app_glue's entry point must survive the linker
    target_link_options(${name} PRIVATE -Wl,-u,ANativeActivity_onCreate -Wl,-z,max-page-size=16384)
endfunction()

# Zombies (examples/zombies_module)
set(ZOMBIES_DIR ${PAKAL_ROOT}/examples/zombies_module)
pakal_game(pakal_zombies ${ZOMBIES_DIR}
    ${ZOMBIES_DIR}/ZombiesModule.cpp ${ZOMBIES_DIR}/ZombiesLevelState.cpp ${ZOMBIES_DIR}/ZombieScript.cpp
    ${ZOMBIES_DIR}/AutoplayBot.cpp ${ZOMBIES_DIR}/WorldOverlays.cpp ${ZOMBIES_DIR}/ZombiesDevPanel.cpp ${ZOMBIES_DIR}/ZombiesHud.cpp
    ${ZOMBIES_DIR}/ZombiesScripting.cpp ${ZOMBIES_DIR}/ZombiesLoading.cpp ${ZOMBIES_DIR}/LevelLook.cpp ${ZOMBIES_DIR}/CharacterViewer.cpp
    ${ZOMBIES_DIR}/ZombiesGame.cpp ${ZOMBIES_DIR}/Components.cpp ${ZOMBIES_DIR}/GameRules.cpp
    ${ZOMBIES_DIR}/Meta.cpp ${ZOMBIES_DIR}/MenuState.cpp)

# The brawler prototype (examples/brawler_proto)
set(BRAWLER_DIR ${PAKAL_ROOT}/examples/brawler_proto)
pakal_game(pakal_brawler ${BRAWLER_DIR}
    ${BRAWLER_DIR}/BrawlerModule.cpp ${BRAWLER_DIR}/BrawlerLevelState.cpp ${BRAWLER_DIR}/BrawlerGame.cpp)

# The dungeon prototype (examples/dungeon_proto), which plays over the network too
set(DUNGEON_DIR ${PAKAL_ROOT}/examples/dungeon_proto)
pakal_game(pakal_dungeon ${DUNGEON_DIR}
    ${DUNGEON_DIR}/DungeonModule.cpp ${DUNGEON_DIR}/DungeonLevelState.cpp ${DUNGEON_DIR}/DungeonMenuState.cpp
    ${DUNGEON_DIR}/DungeonGame.cpp ${DUNGEON_DIR}/DungeonNet.cpp)
target_link_libraries(pakal_dungeon PRIVATE pakal_net)


# The games kept outside the engine's examples (games/<name>/, a folder only some checkouts have): each one builds its
# library in its own android.cmake, with pakal_game; PAKAL_GAME_CHEATS asks for its cheats (its tester's builds)
option(PAKAL_GAME_CHEATS "A game's cheats menu and the debug switches that give an advantage (testers' builds)" OFF)
file(GLOB PAKAL_GAME_RECIPES ${PAKAL_ROOT}/games/*/android.cmake)
foreach(recipe ${PAKAL_GAME_RECIPES})
    get_filename_component(GAME_DIR ${recipe} DIRECTORY)
    include(${recipe})
endforeach()

# ---------------------------------------------------------------------------------------------------
# Shaders for OpenGL ES 3 (ESSL 300), by the same list as the Windows build
# ---------------------------------------------------------------------------------------------------
set(PAKAL_SHADER_SRC ${PAKAL_ROOT}/source/bgfx/shaders)
set(PAKAL_SHADER_DIR ${CMAKE_BINARY_DIR}/apk_assets/Assets/shaders/essl)
# (optional: a 4th argument, the ESSL profile; a 5th, the output's name when one source is built twice)
function(pakal_compile_shader name type varying)
    set(out_name ${name})
    if(ARGC GREATER 4)
        set(out_name ${ARGV4})
    endif()
    set(out ${PAKAL_SHADER_DIR}/${out_name}.bin)
    # compute needs ESSL 3.10 (GLES 3.1); the rest stays on 3.00
    set(profile 300_es)
    if(type STREQUAL "compute")
        set(profile 310_es)
    endif()
    if(ARGC GREATER 3)
        set(profile ${ARGV3})
    endif()
    add_custom_command(OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${PAKAL_SHADER_DIR}
        COMMAND ${PAKAL_SHADERC}
            -f ${PAKAL_SHADER_SRC}/${name}.sc -o ${out}
            --type ${type} --platform android -p ${profile}
            --varyingdef ${PAKAL_SHADER_SRC}/${varying}
            -i ${BGFX_DIR}/src -i ${PAKAL_SHADER_SRC}
        DEPENDS ${PAKAL_SHADER_SRC}/${name}.sc ${PAKAL_SHADER_SRC}/${varying} ${PAKAL_SHADER_SRC}/pakal_lighting.sh ${PAKAL_SHADER_SRC}/pakal_hextile.sh ${PAKAL_SHADER_SRC}/fs_pbr.sh ${PAKAL_SHADER_SRC}/fs_mesh.sh ${PAKAL_SHADER_SRC}/pakal_sky.sh ${PAKAL_SHADER_SRC}/pakal_env.sh ${PAKAL_SHADER_SRC}/pakal_local_lights.sh ${PAKAL_SHADER_SRC}/pakal_precision.sh ${PAKAL_SHADER_SRC}/pakal_cutout.sh ${PAKAL_SHADER_SRC}/pakal_wind.sh ${PAKAL_SHADER_SRC}/pakal_ao_depth.sh ${PAKAL_SHADER_SRC}/fs_ao.sh ${PAKAL_SHADER_SRC}/fs_grass.sh
        VERBATIM)
    set(PAKAL_SHADER_OUTPUTS ${PAKAL_SHADER_OUTPUTS} ${out} PARENT_SCOPE)
endfunction()

pakal_compile_shader(vs_mesh vertex varying_mesh.def.sc)
pakal_compile_shader(vs_skin vertex varying_skin.def.sc)
pakal_compile_shader(vs_skin_pbr vertex varying_skin_pbr.def.sc)
pakal_compile_shader(vs_pbr vertex varying_pbr.def.sc)
pakal_compile_shader(fs_pbr fragment varying_pbr.def.sc)
pakal_compile_shader(fs_pbr_hex fragment varying_pbr.def.sc)
pakal_compile_shader(fs_pbr_env fragment varying_pbr.def.sc)
pakal_compile_shader(fs_pbr_hex_env fragment varying_pbr.def.sc)
# the lit shaders with the local lights built in, for a frame that has a light (the plain ones carry none of them)
pakal_compile_shader(fs_pbr_lights fragment varying_pbr.def.sc)
pakal_compile_shader(fs_pbr_hex_lights fragment varying_pbr.def.sc)
pakal_compile_shader(fs_pbr_env_lights fragment varying_pbr.def.sc)
pakal_compile_shader(fs_pbr_hex_env_lights fragment varying_pbr.def.sc)
pakal_compile_shader(fs_mesh fragment varying_mesh.def.sc)
pakal_compile_shader(fs_mesh_hex fragment varying_mesh.def.sc)
pakal_compile_shader(fs_mesh_clay fragment varying_mesh.def.sc)
pakal_compile_shader(fs_mesh_env fragment varying_mesh.def.sc)
pakal_compile_shader(fs_mesh_hex_env fragment varying_mesh.def.sc)
pakal_compile_shader(fs_mesh_lights fragment varying_mesh.def.sc)
pakal_compile_shader(fs_mesh_hex_lights fragment varying_mesh.def.sc)
pakal_compile_shader(fs_mesh_clay_lights fragment varying_mesh.def.sc)
pakal_compile_shader(fs_mesh_env_lights fragment varying_mesh.def.sc)
pakal_compile_shader(fs_mesh_hex_env_lights fragment varying_mesh.def.sc)
pakal_compile_shader(vs_sky vertex varying_sky.def.sc)
pakal_compile_shader(fs_sky fragment varying_sky.def.sc)
pakal_compile_shader(fs_env_sky fragment varying_sky.def.sc)
pakal_compile_shader(fs_env_filter fragment varying_sky.def.sc)
pakal_compile_shader(vs_shadow vertex varying_shadow.def.sc)
pakal_compile_shader(vs_pbr_inst vertex varying_pbr.def.sc)
pakal_compile_shader(vs_mesh_inst vertex varying_mesh.def.sc)
pakal_compile_shader(vs_shadow_inst vertex varying_shadow.def.sc)
pakal_compile_shader(vs_shadow_cutout vertex varying_shadow_cutout.def.sc)
pakal_compile_shader(fs_shadow_cutout fragment varying_shadow_cutout.def.sc)
pakal_compile_shader(vs_grass vertex varying_grass.def.sc)
pakal_compile_shader(fs_grass fragment varying_grass.def.sc)
pakal_compile_shader(fs_grass_lights fragment varying_grass.def.sc)
pakal_compile_shader(vs_gpu_particle vertex varying_particle.def.sc)
pakal_compile_shader(cs_particles compute varying_particle.def.sc)
pakal_compile_shader(vs_shadow_skin vertex varying_shadow.def.sc)
pakal_compile_shader(fs_shadow fragment varying_shadow.def.sc)
pakal_compile_shader(vs_post vertex varying_post.def.sc)
pakal_compile_shader(fs_post fragment varying_post.def.sc)
pakal_compile_shader(fs_fsr_easu fragment varying_post.def.sc)
pakal_compile_shader(fs_fsr_rcas fragment varying_post.def.sc)
# GSR reads with texture gather (ESSL 3.10); a program's two shaders must be of the same version: vs_post built again
pakal_compile_shader(fs_gsr fragment varying_post.def.sc 310_es)
pakal_compile_shader(vs_post vertex varying_post.def.sc 310_es vs_post_es31)
pakal_compile_shader(fs_bloom_down fragment varying_post.def.sc)
pakal_compile_shader(fs_bloom_blur fragment varying_post.def.sc)
pakal_compile_shader(fs_ao fragment varying_post.def.sc)
pakal_compile_shader(fs_ao_contact fragment varying_post.def.sc)
pakal_compile_shader(fs_ao_blur fragment varying_post.def.sc)
pakal_compile_shader(vs_particle vertex varying_particle.def.sc)
pakal_compile_shader(fs_particle fragment varying_particle.def.sc)
pakal_compile_shader(fs_particle_sprite fragment varying_particle.def.sc)
pakal_compile_shader(vs_sprite_simple vertex varying_sprite.def.sc)
pakal_compile_shader(fs_sprite_simple fragment varying_sprite.def.sc)
pakal_compile_shader(vs_ui vertex varying_ui.def.sc)
pakal_compile_shader(fs_ui fragment varying_ui.def.sc)
add_custom_target(PakalShadersEssl ALL DEPENDS ${PAKAL_SHADER_OUTPUTS})
