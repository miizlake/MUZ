cmake_minimum_required(VERSION 3.16)
project(muz VERSION 0.9.4 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(CMAKE_SYSTEM_NAME STREQUAL "WASI")
    set(MUZ_TARGET_WASI ON)
else()
    set(MUZ_TARGET_WASI OFF)
endif()

if(EMSCRIPTEN OR MUZ_TARGET_WASI)
    set(MUZ_STATIC_ONLY ON)
else()
    set(MUZ_STATIC_ONLY OFF)
endif()

option(MUZ_BUILD_SHARED "Build shared libmuz and native FFI plugin" ON)
if(MUZ_STATIC_ONLY)
    set(MUZ_BUILD_SHARED OFF)
endif()

option(MUZ_BUILD_TESTS "Build MUZ unit and integration test suite" ON)

if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX)
elseif(WIN32)
    add_compile_options(-Wall -Wextra -Wpedantic)
    add_compile_definitions(_WIN32_WINNT=0x0A00)
    option(MUZ_MINGW_STATIC_RUNTIME "Statically link MinGW libgcc/libstdc++/winpthread for standalone Windows binaries" ON)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

if(APPLE)
    set(CMAKE_MACOSX_RPATH ON)
    set(CMAKE_INSTALL_RPATH "@loader_path/../lib;@loader_path")
elseif(UNIX AND NOT ANDROID AND NOT MUZ_STATIC_ONLY)
    set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib;$ORIGIN")
endif()

set(MUZ_CORE_SOURCES
    src/muz/common.cpp
    src/muz/token.cpp
    src/muz/lexer.cpp
    src/muz/ast.cpp
    src/muz/parser.cpp
    src/muz/types.cpp
    src/muz/semantic.cpp
    src/muz/utf8.cpp
    src/muz/value.cpp
    src/muz/json.cpp
    src/muz/bytecode.cpp
    src/muz/compiler.cpp
    src/muz/stdlib.cpp
    src/muz/stdlib_ext.cpp
    src/muz/module.cpp
    src/muz/vm.cpp
    src/muz/engine.cpp
    src/muz/semver.cpp
    src/muz/pkg.cpp
    src/muz/debugger.cpp
    src/muz/repl.cpp
    src/muz/devtools.cpp
    src/muz/lsp.cpp
    src/muz/env_manager.cpp
    src/muz/selfhost_verify.cpp
    src/muz/platform.cpp
    src/muz/compat.cpp
    src/muz/ffi.cpp
    src/muz/deploy.cpp
    src/muz/wasm_backend.cpp
    src/muz/muz_c_api.cpp
)

add_library(muz_core STATIC ${MUZ_CORE_SOURCES})
target_include_directories(muz_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

if(NOT MUZ_STATIC_ONLY)
    find_package(Threads REQUIRED)
    target_link_libraries(muz_core PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
endif()

if(ANDROID)
    # Termux / Android bionic links liblog/libdl automatically when needed
    target_compile_definitions(muz_core PUBLIC MUZ_PLATFORM_ANDROID=1)
elseif(MUZ_TARGET_WASI)
    target_compile_definitions(muz_core PUBLIC MUZ_PLATFORM_WASI=1)
elseif(EMSCRIPTEN)
    target_compile_definitions(muz_core PUBLIC MUZ_PLATFORM_EMSCRIPTEN=1)
endif()

if(MUZ_BUILD_SHARED)
    add_library(muz_shared SHARED ${MUZ_CORE_SOURCES})
    set_target_properties(muz_shared PROPERTIES OUTPUT_NAME muz VERSION 0.9.4 SOVERSION 1)
    target_compile_definitions(muz_shared PRIVATE MUZ_BUILDING_SHARED)
    target_include_directories(muz_shared PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(muz_shared PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
    if(ANDROID)
        target_compile_definitions(muz_shared PUBLIC MUZ_PLATFORM_ANDROID=1)
    elseif(MINGW AND MUZ_MINGW_STATIC_RUNTIME)
        target_link_options(muz_shared PRIVATE -static)
    endif()

    # Cross-platform controlled FFI test/example plugin (.so / .dylib / .dll)
    add_library(muz_ffi_plugin SHARED examples/phase9/ffi_plugin.c)
    set_target_properties(muz_ffi_plugin PROPERTIES
        OUTPUT_NAME ffi_plugin
        PREFIX ""
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/examples/phase9"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/examples/phase9"
    )
    target_include_directories(muz_ffi_plugin PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_link_libraries(muz_ffi_plugin PRIVATE muz_shared)
    if(WIN32)
        target_compile_definitions(muz_ffi_plugin PRIVATE MUZ_USE_SHARED)
    endif()
    if(APPLE)
        set_target_properties(muz_ffi_plugin PROPERTIES
            INSTALL_RPATH "@loader_path/../.."
            BUILD_WITH_INSTALL_RPATH OFF
        )
    elseif(UNIX AND NOT ANDROID)
        set_target_properties(muz_ffi_plugin PROPERTIES
            INSTALL_RPATH "$ORIGIN/../.."
            BUILD_WITH_INSTALL_RPATH OFF
        )
    endif()
endif()

add_executable(muz src/muz/main.cpp)
target_link_libraries(muz PRIVATE muz_core)
if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT MUZ_STATIC_ONLY)
    target_link_options(muz PRIVATE -rdynamic)
elseif(MINGW AND MUZ_MINGW_STATIC_RUNTIME)
    target_link_options(muz PRIVATE -static)
endif()
if(EMSCRIPTEN)
    target_compile_options(muz PRIVATE -fexceptions)
    target_compile_options(muz_core PUBLIC -fexceptions)
    target_link_options(muz PRIVATE
        -fexceptions
        -sALLOW_MEMORY_GROWTH=1
        -sFORCE_FILESYSTEM=1
        -sSTACK_SIZE=4194304
        -sEXPORTED_RUNTIME_METHODS=FS,callMain
    )
endif()

if(MUZ_BUILD_TESTS)
    enable_testing()

    add_executable(muz_tests
        tests/test_main.cpp
        tests/test_lexer.cpp
        tests/test_parser.cpp
        tests/test_semantic.cpp
        tests/test_vm.cpp
        tests/test_stdlib.cpp
        tests/test_stdlib_ext.cpp
        tests/test_modules.cpp
        tests/test_diagnostics.cpp
        tests/test_types.cpp
        tests/test_phase6.cpp
        tests/test_phase7.cpp
        tests/test_phase8.cpp
        tests/test_phase9.cpp
        tests/test_phase92.cpp
    )
    target_link_libraries(muz_tests PRIVATE muz_core)
    if(UNIX AND NOT APPLE AND NOT ANDROID AND NOT MUZ_STATIC_ONLY)
        target_link_options(muz_tests PRIVATE -rdynamic)
    elseif(MINGW AND MUZ_MINGW_STATIC_RUNTIME)
        target_link_options(muz_tests PRIVATE -static)
    endif()
    if(MUZ_BUILD_SHARED)
        add_dependencies(muz_tests muz_ffi_plugin muz)
    else()
        add_dependencies(muz_tests muz)
    endif()

    add_test(NAME muz_unit_and_integration_tests COMMAND muz_tests WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    if(MUZ_BUILD_SHARED)
        set_tests_properties(muz_unit_and_integration_tests PROPERTIES
            ENVIRONMENT "MUZ_FFI_PLUGIN_PATH=$<TARGET_FILE:muz_ffi_plugin>"
        )
        if(WIN32)
            set_tests_properties(muz_unit_and_integration_tests PROPERTIES
                ENVIRONMENT "MUZ_FFI_PLUGIN_PATH=$<TARGET_FILE:muz_ffi_plugin>;PATH=$<TARGET_FILE_DIR:muz_shared>\;$ENV{PATH}"
            )
        endif()
    endif()
endif()

if(MUZ_BUILD_SHARED)
    install(TARGETS muz muz_core muz_shared
        RUNTIME DESTINATION bin
        LIBRARY DESTINATION lib
        ARCHIVE DESTINATION lib
    )
else()
    install(TARGETS muz muz_core
        RUNTIME DESTINATION bin
        ARCHIVE DESTINATION lib
    )
endif()
install(FILES include/muz/muz_c_api.h include/muz/wasm_backend.hpp DESTINATION include/muz)
install(FILES scripts/run_wasm.mjs DESTINATION share/muz/scripts)

