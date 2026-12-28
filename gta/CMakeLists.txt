cmake_minimum_required(VERSION 3.20)
project(GtaCraft LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "ОШИБКА: Выбрана 64-битная архитектура! GTA SA требует x86.")
endif()

# Фиксируем Release и статический рантайм /MT
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

set(PLUGIN_SDK_DIR "${CMAKE_CURRENT_SOURCE_DIR}/plugin-sdk")

add_compile_definitions(
    GTASA
    RW
    PLUGIN_SGV_10US
    _DX9_SDK_INSTALLED
    _CRT_SECURE_NO_WARNINGS
    # The x86 static STL of MSVC 14.50 lacks the vectorized min/max_element helpers its headers call.
    _USE_STD_VECTOR_ALGORITHMS=0
)

if(MSVC)
    add_compile_options(/std:c++latest /Zc:offsetof- /utf-8 /MP)
endif()

include_directories(
    "${PLUGIN_SDK_DIR}/plugin_sa"
    "${PLUGIN_SDK_DIR}/plugin_sa/game_sa"
    "${PLUGIN_SDK_DIR}/plugin_sa/game_sa/rw"
    "${PLUGIN_SDK_DIR}/plugin_sa/game_sa/enums"
    "${PLUGIN_SDK_DIR}/shared"
    "${PLUGIN_SDK_DIR}/shared/game"
    "${PLUGIN_SDK_DIR}/safetyhook"
    "${CMAKE_CURRENT_SOURCE_DIR}/../protocol"
)

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS "src/*.cpp" "src/*.h")

add_library(GtaCraft SHARED ${SOURCES})

set_target_properties(GtaCraft PROPERTIES 
    SUFFIX ".asi"
    PREFIX ""
)

target_link_libraries(GtaCraft PRIVATE 
    "${PLUGIN_SDK_DIR}/output/lib/Plugin.lib"
)