cmake_minimum_required(VERSION 3.23)
project(KakarotAccessNative LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Games install older Visual C++ runtimes (before 14.40), which crash when they lock a mutex that
# the constexpr constructor of newer toolsets left zeroed.
add_compile_definitions(_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)

add_library(kakarot_unreal STATIC ue421.cpp)
target_include_directories(kakarot_unreal PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

add_library(kakarot_native_ui STATIC
    native/ui.cpp
    native/directory.cpp
    native/dispatcher.cpp
    native/localization.cpp
    native/settings.cpp
    native/entry_menus.cpp
    native/book_and_results.cpp
    native/character_menus.cpp
    native/community.cpp
    native/emblem_names.cpp
    native/descriptions.cpp
    native/dialogue.cpp
    native/field_menu.cpp
    native/hud.cpp
    native/inventory.cpp
    native/keyhelp.cpp
    native/map_menu.cpp
    native/minigame_prompts.cpp
    native/notices.cpp
    native/options_menus.cpp
    native/shell_menus.cpp
    native/shop_menus.cpp)
target_link_libraries(kakarot_native_ui PUBLIC kakarot_unreal)
target_include_directories(kakarot_native_ui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/native")
target_compile_options(kakarot_native_ui PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

add_library(kakarot_native_platform STATIC native/input.cpp native/audio.cpp)
target_link_libraries(kakarot_native_platform PRIVATE user32 ole32)
target_include_directories(kakarot_native_platform PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/native")
target_compile_options(kakarot_native_platform PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

add_library(kakarot_native_guidance STATIC
    native/guidance.cpp native/orb_detours.cpp native/orb_observation.cpp
    native/race.cpp native/race_path.cpp native/terrain_route.cpp)
target_include_directories(kakarot_native_guidance PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/native")
target_link_libraries(kakarot_native_guidance PUBLIC kakarot_unreal)

include(FetchContent)
FetchContent_Declare(minhook
    URL https://codeload.github.com/TsudaKageyu/minhook/zip/refs/tags/v1.3.4
    URL_HASH SHA256=172708123DAA0C98D20D3A980B16A50BE14AF243DC95DEE6F79C24193AD010E4
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(minhook)

add_library(kakarot_native_runtime STATIC
    native/census.cpp native/dev_commands.cpp native/runtime.cpp native/runtime_navigation.cpp
    native/speech.cpp native/world_navigation.cpp native/world_poi_observation.cpp)
target_include_directories(kakarot_native_runtime PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../libs/prism/include")
target_compile_options(kakarot_native_runtime PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
target_link_libraries(kakarot_native_runtime PUBLIC kakarot_native_ui kakarot_native_platform kakarot_native_guidance)

# Release: one DLL. Development (-DKAKAROT_HOT_RELOAD=ON, its own build folder): a resident host
# DLL that serves the development pipe and reloads KakarotAccess.Core.dll while the game runs.
option(KAKAROT_HOT_RELOAD "Build the development host and a reloadable core DLL" OFF)
if(KAKAROT_HOT_RELOAD)
    add_library(KakarotAccess.Native SHARED entry.cpp dev_host.cpp)
    target_compile_definitions(KakarotAccess.Native PRIVATE KAKAROT_HOT_RELOAD=1)
    target_link_libraries(KakarotAccess.Native PRIVATE minhook bcrypt kakarot_unreal)
    add_library(KakarotAccess.Core SHARED core.cpp)
    target_compile_definitions(KakarotAccess.Core PRIVATE KAKAROT_CORE_DLL=1)
    target_compile_options(KakarotAccess.Core PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    target_link_libraries(KakarotAccess.Core PRIVATE kakarot_native_runtime)
else()
    add_library(KakarotAccess.Native SHARED entry.cpp core.cpp)
    target_compile_options(KakarotAccess.Native PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    target_link_libraries(KakarotAccess.Native PRIVATE minhook bcrypt kakarot_native_runtime)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(kakarot_native_ui_tests native/tests/ui_tests.cpp)
    target_link_libraries(kakarot_native_ui_tests PRIVATE kakarot_native_ui)
    add_test(NAME kakarot_native_ui COMMAND kakarot_native_ui_tests)
    add_executable(kakarot_native_dialogue_tests native/tests/dialogue_tests.cpp)
    target_link_libraries(kakarot_native_dialogue_tests PRIVATE kakarot_native_ui)
    target_compile_options(kakarot_native_dialogue_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME kakarot_native_dialogue COMMAND kakarot_native_dialogue_tests)
    add_executable(kakarot_native_inventory_tests native/tests/inventory_tests.cpp)
    target_link_libraries(kakarot_native_inventory_tests PRIVATE kakarot_native_ui)
    add_test(NAME kakarot_native_inventory COMMAND kakarot_native_inventory_tests)
    add_executable(kakarot_native_localization_tests native/tests/localization_tests.cpp)
    target_link_libraries(kakarot_native_localization_tests PRIVATE kakarot_native_ui)
    target_compile_options(kakarot_native_localization_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    set(MOD_LANGUAGE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../mod/KakarotAccess/Resources/lang")
    add_executable(kakarot_native_map_menu_tests native/tests/map_menu_tests.cpp)
    target_link_libraries(kakarot_native_map_menu_tests PRIVATE kakarot_native_ui)
    target_compile_options(kakarot_native_map_menu_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME kakarot_native_map_menus COMMAND kakarot_native_map_menu_tests "${MOD_LANGUAGE_FILES}")
    add_test(NAME kakarot_native_localization COMMAND kakarot_native_localization_tests "${MOD_LANGUAGE_FILES}")
    add_executable(kakarot_native_entry_menu_tests native/tests/entry_menu_tests.cpp)
    target_link_libraries(kakarot_native_entry_menu_tests PRIVATE kakarot_native_ui)
    add_test(NAME kakarot_native_entry_menus COMMAND kakarot_native_entry_menu_tests "${MOD_LANGUAGE_FILES}")
    add_executable(kakarot_native_book_and_results_tests native/tests/book_and_results_tests.cpp)
    target_link_libraries(kakarot_native_book_and_results_tests PRIVATE kakarot_native_ui)
    target_compile_options(kakarot_native_book_and_results_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME kakarot_native_book_and_results COMMAND kakarot_native_book_and_results_tests "${MOD_LANGUAGE_FILES}")
    add_executable(kakarot_native_notices_tests native/tests/notices_tests.cpp)
    target_link_libraries(kakarot_native_notices_tests PRIVATE kakarot_native_ui)
    add_test(NAME kakarot_native_notices COMMAND kakarot_native_notices_tests "${MOD_LANGUAGE_FILES}")
    add_executable(kakarot_native_community_tests native/tests/community_tests.cpp)
    target_link_libraries(kakarot_native_community_tests PRIVATE kakarot_native_ui)
    add_test(NAME kakarot_native_community COMMAND kakarot_native_community_tests "${MOD_LANGUAGE_FILES}")
    add_executable(kakarot_native_character_menu_tests native/tests/character_menu_tests.cpp)
    target_link_libraries(kakarot_native_character_menu_tests PRIVATE kakarot_native_ui)
    target_compile_options(kakarot_native_character_menu_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME kakarot_native_character_menus COMMAND kakarot_native_character_menu_tests "${MOD_LANGUAGE_FILES}")
    add_executable(kakarot_native_options_menu_tests native/tests/options_menu_tests.cpp)
    target_link_libraries(kakarot_native_options_menu_tests PRIVATE kakarot_native_ui)
    add_test(NAME kakarot_native_options_menus COMMAND kakarot_native_options_menu_tests)
    add_executable(kakarot_native_minigame_prompt_tests native/tests/minigame_prompt_tests.cpp)
    target_link_libraries(kakarot_native_minigame_prompt_tests PRIVATE kakarot_native_ui)
    add_test(NAME kakarot_native_minigame_prompts COMMAND kakarot_native_minigame_prompt_tests)
    add_executable(kakarot_native_shop_menu_tests native/tests/shop_menu_tests.cpp)
    target_link_libraries(kakarot_native_shop_menu_tests PRIVATE kakarot_native_ui)
    add_test(NAME kakarot_native_shop_menus COMMAND kakarot_native_shop_menu_tests)
    add_executable(kakarot_native_platform_tests native/tests/platform_tests.cpp)
    target_link_libraries(kakarot_native_platform_tests PRIVATE kakarot_native_platform)
    add_test(NAME kakarot_native_platform COMMAND kakarot_native_platform_tests)
    add_executable(kakarot_native_guidance_tests native/tests/guidance_tests.cpp)
    target_link_libraries(kakarot_native_guidance_tests PRIVATE kakarot_native_guidance)
    add_test(NAME kakarot_native_guidance COMMAND kakarot_native_guidance_tests)
    add_executable(kakarot_native_orb_detours_tests native/tests/orb_detours_tests.cpp)
    target_link_libraries(kakarot_native_orb_detours_tests PRIVATE kakarot_native_guidance)
    add_test(NAME kakarot_native_orb_detours COMMAND kakarot_native_orb_detours_tests)
    add_executable(kakarot_native_orb_observation_tests native/tests/orb_observation_tests.cpp)
    target_link_libraries(kakarot_native_orb_observation_tests PRIVATE kakarot_native_guidance)
    add_test(NAME kakarot_native_orb_observation COMMAND kakarot_native_orb_observation_tests)
    add_executable(kakarot_native_terrain_tests native/tests/terrain_route_tests.cpp)
    target_link_libraries(kakarot_native_terrain_tests PRIVATE kakarot_native_guidance)
    add_test(NAME kakarot_native_terrain COMMAND kakarot_native_terrain_tests)
    add_executable(kakarot_object_index_tests tests/object_index_tests.cpp)
    target_include_directories(kakarot_object_index_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME kakarot_object_index COMMAND kakarot_object_index_tests)
    add_executable(kakarot_native_speech_tests native/tests/speech_tests.cpp)
    target_link_libraries(kakarot_native_speech_tests PRIVATE kakarot_native_runtime)
    target_compile_options(kakarot_native_speech_tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME kakarot_native_speech COMMAND kakarot_native_speech_tests
        "${CMAKE_CURRENT_BINARY_DIR}/native-speech-tests.log")
    add_executable(kakarot_native_world_navigation_tests native/tests/world_navigation_tests.cpp)
    target_link_libraries(kakarot_native_world_navigation_tests PRIVATE kakarot_native_runtime)
    add_test(NAME kakarot_native_world_navigation COMMAND kakarot_native_world_navigation_tests)
    add_executable(kakarot_native_world_poi_tests native/tests/world_poi_observation_tests.cpp)
    target_link_libraries(kakarot_native_world_poi_tests PRIVATE kakarot_native_runtime)
    add_test(NAME kakarot_native_world_poi COMMAND kakarot_native_world_poi_tests)
    if(KAKAROT_HOT_RELOAD)
        add_executable(kakarot_dev_host_tests tests/dev_host_tests.cpp dev_host.cpp)
        target_include_directories(kakarot_dev_host_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
        add_dependencies(kakarot_dev_host_tests KakarotAccess.Core)
        add_test(NAME kakarot_dev_host COMMAND kakarot_dev_host_tests $<TARGET_FILE:KakarotAccess.Core>)
    endif()
endif()
