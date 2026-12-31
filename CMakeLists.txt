cmake_minimum_required(VERSION 3.16)

project(M5CardputerZeroFiles VERSION 1.0.4 LANGUAGES C CXX ASM)

option(FILES_USE_SDL "Use LVGL's SDL backend for desktop testing" ON)
option(FILES_CONVERT_ASSETS "Convert image assets during CMake configure" ON)
option(BUILD_TESTING "Build Files tests" OFF)
set(FILES_BIN_NAME "M5CardputerZero-Files" CACHE STRING "Output executable name")

if(NOT DEFINED FILES_USE_PULSEAUDIO)
    if(FILES_USE_SDL)
        set(FILES_USE_PULSEAUDIO OFF)
    else()
        set(FILES_USE_PULSEAUDIO ON)
    endif()
endif()

include(CTest)

if(APPLE AND NOT FILES_USE_SDL)
    message(FATAL_ERROR "macOS builds only support FILES_USE_SDL=ON.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(FILES_ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(FILES_SRC_DIR "${FILES_ROOT}/src")
set(FILES_DEPS_DIR "${FILES_ROOT}/dependencies")
set(FILES_LVGL_DIR "${FILES_DEPS_DIR}/lvgl")
set(FILES_SPDLOG_DIR "${FILES_DEPS_DIR}/spdlog")
set(FILES_SMOOTH_UI_DIR "${FILES_DEPS_DIR}/smooth_ui_toolkit")
set(FILES_MINIAUDIO_DIR "${FILES_DEPS_DIR}/miniaudio")
set(FILES_BOX2D_DIR "${FILES_DEPS_DIR}/box2d")
set(FILES_SYSTEM_LIBS ${CMAKE_DL_LIBS})

if(UNIX AND NOT APPLE)
    list(APPEND FILES_SYSTEM_LIBS m)
endif()

if(APPLE)
    list(APPEND CMAKE_PREFIX_PATH "/opt/homebrew" "/usr/local")
endif()

if(NOT DEFINED Python3_EXECUTABLE)
    foreach(candidate IN ITEMS
        "${FILES_ROOT}/.venv/bin/python"
        "${FILES_ROOT}/../.venv/bin/python"
        "${FILES_ROOT}/../../.venv/bin/python"
    )
        if(EXISTS "${candidate}")
            execute_process(
                COMMAND "${candidate}" -m pip --version
                RESULT_VARIABLE FILES_PYTHON_PIP_RESULT
                OUTPUT_QUIET
                ERROR_QUIET
            )
            if(FILES_PYTHON_PIP_RESULT EQUAL 0)
                set(Python3_EXECUTABLE "${candidate}")
                break()
            endif()
        endif()
    endforeach()
endif()

foreach(required_dir IN LISTS FILES_LVGL_DIR FILES_SPDLOG_DIR FILES_SMOOTH_UI_DIR FILES_MINIAUDIO_DIR FILES_BOX2D_DIR)
    if(NOT EXISTS "${required_dir}")
        message(FATAL_ERROR "Missing dependency: ${required_dir}. Run ./bootstrap.sh first.")
    endif()
endforeach()

find_package(Python3 COMPONENTS Interpreter REQUIRED)
find_package(Threads REQUIRED)
find_package(PkgConfig QUIET)

if(FILES_CONVERT_ASSETS)
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" "${FILES_SRC_DIR}/assets/convert_images.py"
        WORKING_DIRECTORY "${FILES_ROOT}"
        RESULT_VARIABLE FILES_ASSET_RESULT
    )
    if(NOT FILES_ASSET_RESULT EQUAL 0)
        message(FATAL_ERROR "Image asset conversion failed")
    endif()
endif()

set(LV_BUILD_CONF_PATH "${FILES_ROOT}/lv_conf.h" CACHE PATH "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)

set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_BENCH OFF CACHE BOOL "" FORCE)

set(SMOOTH_UI_TOOLKIT_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SMOOTH_UI_TOOLKIT_BUILD_TEST OFF CACHE BOOL "" FORCE)

set(BOX2D_SAMPLES OFF CACHE BOOL "" FORCE)
set(BOX2D_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(BOX2D_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(BOX2D_VALIDATE OFF CACHE BOOL "" FORCE)

add_subdirectory("${FILES_LVGL_DIR}" EXCLUDE_FROM_ALL)
# LVGL uses this font directly in its themes and widgets.
set(FILES_DEFAULT_FONT_C "${FILES_SRC_DIR}/assets/res_c/font_montserrat_medium_14.c")
target_sources(lvgl PRIVATE "${FILES_DEFAULT_FONT_C}")
add_subdirectory("${FILES_SPDLOG_DIR}" EXCLUDE_FROM_ALL)
add_subdirectory("${FILES_SMOOTH_UI_DIR}" EXCLUDE_FROM_ALL)
add_subdirectory("${FILES_BOX2D_DIR}" EXCLUDE_FROM_ALL)

function(files_add_sdl2_parent_include target imported_target)
    if(NOT TARGET "${imported_target}")
        return()
    endif()

    get_target_property(sdl2_include_dirs "${imported_target}" INTERFACE_INCLUDE_DIRECTORIES)
    if(NOT sdl2_include_dirs)
        return()
    endif()

    foreach(sdl2_include_dir IN LISTS sdl2_include_dirs)
        if(sdl2_include_dir MATCHES "/SDL2$")
            get_filename_component(sdl2_parent_include_dir "${sdl2_include_dir}" DIRECTORY)
            target_include_directories("${target}" SYSTEM PRIVATE "${sdl2_parent_include_dir}")
        endif()
    endforeach()
endfunction()

target_compile_definitions(lvgl PUBLIC
    FILES_LVGL_USE_SDL=$<IF:$<BOOL:${FILES_USE_SDL}>,1,0>
    FILES_LVGL_FS_POSIX_PATH=""
)

if(FILES_USE_SDL)
    if(PkgConfig_FOUND)
        pkg_check_modules(SDL2 QUIET IMPORTED_TARGET sdl2)
    endif()

    if(SDL2_FOUND)
        target_link_libraries(lvgl PRIVATE PkgConfig::SDL2)
        files_add_sdl2_parent_include(lvgl PkgConfig::SDL2)
        set(FILES_SDL_LIBS PkgConfig::SDL2)
    else()
        find_package(SDL2 CONFIG QUIET)
        if(TARGET SDL2::SDL2)
            target_link_libraries(lvgl PRIVATE SDL2::SDL2)
            files_add_sdl2_parent_include(lvgl SDL2::SDL2)
            set(FILES_SDL_LIBS SDL2::SDL2)
        else()
            find_package(SDL2 REQUIRED)
            target_include_directories(lvgl SYSTEM PRIVATE ${SDL2_INCLUDE_DIRS})
            foreach(sdl2_include_dir IN LISTS SDL2_INCLUDE_DIRS)
                if(sdl2_include_dir MATCHES "/SDL2$")
                    get_filename_component(sdl2_parent_include_dir "${sdl2_include_dir}" DIRECTORY)
                    target_include_directories(lvgl SYSTEM PRIVATE "${sdl2_parent_include_dir}")
                endif()
            endforeach()
            set(FILES_SDL_LIBS ${SDL2_LIBRARIES})
        endif()
    endif()
endif()

file(GLOB FILES_CPP CONFIGURE_DEPENDS
    "${FILES_SRC_DIR}/core/*.cpp"
    "${FILES_SRC_DIR}/assets/*.cpp"
    "${FILES_SRC_DIR}/hal/*.cpp"
    "${FILES_SRC_DIR}/input/*.cpp"
    "${FILES_SRC_DIR}/models/*.cpp"
    "${FILES_SRC_DIR}/view_models/*.cpp"
    "${FILES_SRC_DIR}/views/*.cpp"
)
file(GLOB_RECURSE FILES_PREVIEW_CPP CONFIGURE_DEPENDS
    "${FILES_SRC_DIR}/preview/*.cpp"
    "${FILES_SRC_DIR}/preview/*.c"
)
file(GLOB_RECURSE FILES_ASSET_C CONFIGURE_DEPENDS
    "${FILES_SRC_DIR}/assets/res_c/*.c"
)
list(REMOVE_ITEM FILES_ASSET_C "${FILES_DEFAULT_FONT_C}")

add_library(files_core OBJECT
    ${FILES_CPP}
    ${FILES_PREVIEW_CPP}
    ${FILES_ASSET_C}
)

target_include_directories(files_core PUBLIC
    "${FILES_SRC_DIR}"
    "${FILES_SRC_DIR}/assets"
    "${FILES_MINIAUDIO_DIR}"
    "${FILES_LVGL_DIR}/src/libs/tjpgd"
)

if(FILES_USE_SDL AND SDL2_INCLUDE_DIRS)
    target_include_directories(files_core SYSTEM PUBLIC ${SDL2_INCLUDE_DIRS})
endif()

target_compile_definitions(files_core PUBLIC
    FILES_USE_SDL=$<IF:$<BOOL:${FILES_USE_SDL}>,1,0>
    FILES_USE_PULSEAUDIO=$<IF:$<BOOL:${FILES_USE_PULSEAUDIO}>,1,0>
)

target_link_libraries(files_core PUBLIC
    lvgl::lvgl
    box2d
    smooth_ui_toolkit
    spdlog::spdlog
    Threads::Threads
    ${FILES_SDL_LIBS}
    ${FILES_SYSTEM_LIBS}
)

add_executable(${FILES_BIN_NAME} src/main.cpp)
target_link_libraries(${FILES_BIN_NAME} PRIVATE files_core)

set_target_properties(${FILES_BIN_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${FILES_ROOT}/dist"
)

if(BUILD_TESTING)
    add_executable(cardputer_keymap_tests
        tests/cardputer_keymap_test.cpp
        src/input/cardputer_keymap.cpp
    )
    target_include_directories(cardputer_keymap_tests PRIVATE
        "${FILES_SRC_DIR}"
    )
    add_test(NAME cardputer_keymap COMMAND cardputer_keymap_tests)

    add_executable(filesystem_transfer_tests
        tests/filesystem_transfer_test.cpp
        src/models/filesystem_transfer.cpp
        src/models/mount_info.cpp
    )
    target_include_directories(filesystem_transfer_tests PRIVATE
        "${FILES_SRC_DIR}"
    )
    target_link_libraries(filesystem_transfer_tests PRIVATE
        spdlog::spdlog
        Threads::Threads
    )
    add_test(NAME filesystem_transfer COMMAND filesystem_transfer_tests)

    add_executable(file_browser_model_tests
        tests/file_browser_model_test.cpp
        src/core/files_config.cpp
        src/core/files_types.cpp
        src/models/file_browser_model.cpp
        src/models/file_type_registry.cpp
        src/models/filesystem_transfer.cpp
        src/models/mount_info.cpp
        src/models/removable_volumes.cpp
        src/models/command.cpp
    )
    target_include_directories(file_browser_model_tests PRIVATE
        "${FILES_SRC_DIR}"
    )
    target_link_libraries(file_browser_model_tests PRIVATE
        smooth_ui_toolkit
        spdlog::spdlog
        Threads::Threads
    )
    add_test(NAME file_browser_model COMMAND file_browser_model_tests)

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        get_target_property(STORAGE_TEST_SOURCES file_browser_model_tests SOURCES)
        list(REMOVE_ITEM STORAGE_TEST_SOURCES tests/file_browser_model_test.cpp)
        add_executable(storage_package_tests tests/storage_package_test.cpp ${STORAGE_TEST_SOURCES})
        target_include_directories(storage_package_tests PRIVATE "${FILES_SRC_DIR}")
        target_link_libraries(storage_package_tests PRIVATE smooth_ui_toolkit spdlog::spdlog Threads::Threads)
        add_test(NAME storage_package COMMAND storage_package_tests)
        add_executable(files_hardening_probe tests/hardening_probe.cpp ${STORAGE_TEST_SOURCES})
        target_include_directories(files_hardening_probe PRIVATE "${FILES_SRC_DIR}")
        target_link_libraries(files_hardening_probe PRIVATE smooth_ui_toolkit spdlog::spdlog Threads::Threads)
        target_link_options(files_hardening_probe PRIVATE -Wl,--wrap=fsync)
        add_test(NAME storage_command_drain COMMAND files_hardening_probe pipe)
        add_test(NAME storage_command_timeout COMMAND files_hardening_probe timeout)
        add_test(NAME storage_fsync_move COMMAND files_hardening_probe xdev)
        add_library(files_slow_copy SHARED tests/slow_copy.c)
        target_link_libraries(files_slow_copy PRIVATE ${CMAKE_DL_LIBS})
        add_test(NAME storage_cancel_mid COMMAND storage_package_tests cancel-mid)
        set_tests_properties(storage_cancel_mid PROPERTIES
            ENVIRONMENT "LD_PRELOAD=$<TARGET_FILE:files_slow_copy>;FILES_COPY_SLOW_MS=500;ASAN_OPTIONS=verify_asan_link_order=0"
        )
    endif()

    add_executable(jpeg_decoder_tests
        tests/jpeg_decoder_test.cpp
        src/preview/image/draw_buffer.cpp
        src/preview/image/jpeg_decoder.cpp
    )
    target_include_directories(jpeg_decoder_tests PRIVATE
        "${FILES_SRC_DIR}"
        "${FILES_LVGL_DIR}/src/libs/tjpgd"
    )
    target_compile_definitions(jpeg_decoder_tests PRIVATE
        FILES_TEST_JPEG_PATH="${FILES_LVGL_DIR}/examples/libs/tjpgd/img_lvgl_logo.jpg"
        FILES_TEST_MISSING_JPEG_PATH="${CMAKE_CURRENT_BINARY_DIR}/missing-image.jpg"
        FILES_TEST_INVALID_JPEG_PATH="${CMAKE_CURRENT_BINARY_DIR}/invalid-image.jpg"
    )
    target_link_libraries(jpeg_decoder_tests PRIVATE
        lvgl::lvgl
        spdlog::spdlog
        Threads::Threads
        ${FILES_SDL_LIBS}
        ${FILES_SYSTEM_LIBS}
    )
    add_test(NAME jpeg_decoder COMMAND jpeg_decoder_tests)

    add_executable(bmp_decoder_tests
        tests/bmp_decoder_test.cpp
        src/preview/image/bmp_decoder.cpp
        src/preview/image/draw_buffer.cpp
    )
    target_include_directories(bmp_decoder_tests PRIVATE
        "${FILES_SRC_DIR}"
    )
    target_link_libraries(bmp_decoder_tests PRIVATE
        lvgl::lvgl
        spdlog::spdlog
        Threads::Threads
        ${FILES_SDL_LIBS}
        ${FILES_SYSTEM_LIBS}
    )
    add_test(NAME bmp_decoder COMMAND bmp_decoder_tests)

    add_executable(font_coverage_tests
        tests/font_coverage_test.cpp
        src/assets/font_assets.cpp
        src/assets/res_c/font_noto_sans_semibold_12.c
        src/assets/res_c/font_noto_sans_semibold_14.c
        src/assets/res_c/font_noto_sans_jp_semibold_10.c
        src/assets/res_c/font_noto_sans_jp_semibold_12.c
        src/assets/res_c/font_noto_sans_jp_semibold_14.c
        src/assets/res_c/font_noto_sans_mono_semibold_12.c
        src/assets/res_c/font_noto_sans_mono_semibold_14.c
        src/assets/res_c/font_noto_sans_sc_semibold_10.c
        src/assets/res_c/font_noto_sans_sc_semibold_12.c
        src/assets/res_c/font_noto_sans_sc_semibold_14.c
    )
    target_include_directories(font_coverage_tests PRIVATE
        "${FILES_SRC_DIR}"
    )
    target_link_libraries(font_coverage_tests PRIVATE
        lvgl::lvgl
        ${FILES_SYSTEM_LIBS}
    )
    add_test(NAME font_coverage COMMAND font_coverage_tests)

    add_executable(audio_playback_gain_tests
        tests/audio_playback_gain_test.cpp
        src/preview/audio/audio_playback_gain.cpp
    )
    target_include_directories(audio_playback_gain_tests PRIVATE
        "${FILES_SRC_DIR}"
    )
    add_test(NAME audio_playback_gain COMMAND audio_playback_gain_tests)

    add_executable(desktop_entry_tests
        tests/desktop_entry_test.cpp
        src/models/file_type_registry.cpp
        src/preview/external/desktop_entry.cpp
    )
    target_include_directories(desktop_entry_tests PRIVATE
        "${FILES_SRC_DIR}"
    )
    add_test(NAME desktop_entry COMMAND desktop_entry_tests)

    add_executable(external_handler_tests
        tests/external_handler_test.cpp
        src/models/file_type_registry.cpp
        src/preview/external/desktop_entry.cpp
        src/preview/external/external_handler.cpp
    )
    target_include_directories(external_handler_tests PRIVATE
        "${FILES_SRC_DIR}"
    )
    target_link_libraries(external_handler_tests PRIVATE
        spdlog::spdlog
        Threads::Threads
    )
    add_test(NAME external_handler COMMAND external_handler_tests)

    add_executable(open_with_defaults_tests
        tests/open_with_defaults_test.cpp
        src/models/file_type_registry.cpp
        src/preview/external/open_with_defaults.cpp
    )
    target_include_directories(open_with_defaults_tests PRIVATE
        "${FILES_SRC_DIR}"
    )
    target_link_libraries(open_with_defaults_tests PRIVATE
        spdlog::spdlog
        Threads::Threads
    )
    add_test(NAME open_with_defaults COMMAND open_with_defaults_tests)

    add_executable(external_preview_tests
        tests/external_preview_test.cpp
        src/models/file_type_registry.cpp
        src/preview/external/desktop_entry.cpp
        src/preview/external/external_handler.cpp
        src/preview/external/external_preview.cpp
        src/preview/preview_support.cpp
        src/core/files_router.cpp
    )
    target_include_directories(external_preview_tests PRIVATE
        "${FILES_SRC_DIR}"
    )
    target_link_libraries(external_preview_tests PRIVATE
        lvgl::lvgl
        smooth_ui_toolkit
        spdlog::spdlog
        Threads::Threads
        ${FILES_SYSTEM_LIBS}
    )
    add_test(NAME external_preview COMMAND external_preview_tests)

    if(FILES_USE_SDL)
        add_executable(files_app_input_tests
            tests/files_app_input_test.cpp
        )
        target_link_libraries(files_app_input_tests PRIVATE files_core)
        if(UNIX AND NOT APPLE)
            target_link_options(files_app_input_tests PRIVATE "-Wl,--wrap=SDL_GetKeyboardState")
        endif()
        add_test(NAME files_app_capture COMMAND files_app_input_tests capture)
        add_test(NAME files_app_xfiles COMMAND files_app_input_tests xfiles)
        add_test(NAME files_app_sdlqueue COMMAND files_app_input_tests sdlqueue)
        add_test(NAME files_app_info COMMAND files_app_input_tests info)
        add_test(NAME files_app_chooser_single COMMAND files_app_input_tests chooser_single)
        add_test(NAME files_app_chooser_always COMMAND files_app_input_tests chooser_always)
        add_test(NAME files_app_default_builtin COMMAND files_app_input_tests default_builtin)
        add_test(NAME files_app_tabmenu COMMAND files_app_input_tests tabmenu)
        add_test(NAME files_app_stale_default COMMAND files_app_input_tests stale_default)
        add_test(NAME files_app_save_fail COMMAND files_app_input_tests save_fail)
        add_test(NAME files_app_chooser_builtin COMMAND files_app_input_tests chooser_builtin)
        add_test(NAME files_app_clear_fail COMMAND files_app_input_tests clear_fail)
        add_test(NAME files_app_chooser_scroll COMMAND files_app_input_tests chooser_scroll)
        add_test(NAME files_app_stale_no_handlers COMMAND files_app_input_tests stale_no_handlers)
        add_test(NAME files_app_chooser_root_esc COMMAND files_app_input_tests chooser_root_esc)
        add_test(NAME files_app_openwith_gone COMMAND files_app_input_tests openwith_gone)
        add_test(NAME files_app_chooser_long COMMAND files_app_input_tests chooser_long)
        add_test(NAME files_app_chooser_volume COMMAND files_app_input_tests chooser_volume)
        add_test(NAME files_app_places_actions COMMAND files_app_input_tests places_actions)
        add_test(NAME files_app_openwith_volume_remove COMMAND files_app_input_tests openwith_volume_remove)
        add_test(NAME files_app_builtin_volume_remove COMMAND files_app_input_tests builtin_volume_remove)
        if(UNIX AND NOT APPLE)
            add_test(NAME files_app_esccross COMMAND files_app_input_tests esccross)
            add_test(NAME files_app_longesc COMMAND files_app_input_tests longesc)
        endif()
    endif()
endif()
