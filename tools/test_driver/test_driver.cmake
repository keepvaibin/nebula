# The test runs' targets: a test build passes this file to the root CMakeLists.txt as NEBULA_EXTRA_CMAKE, which
# includes it after galaxy_test. Never in an install.

# The test runs' extension (--extension): runs the harness's plan (tools/lumacore/luma_test.py) and keeps the sound.
set(test_extension ${CMAKE_CURRENT_LIST_DIR}/extension)
add_library(nebula_test_extension MODULE ${test_extension}/test_extension.cpp ${test_extension}/harness.cpp
    ${test_extension}/test_services.cpp ${test_extension}/data_guard.cpp ${test_extension}/process_memory.cpp ${test_extension}/heap_callers.cpp
    ${rt}/hidden_start.cpp)
target_link_libraries(nebula_test_extension PRIVATE galaxy_runtime_abi)
# The stand-in OpenXR runtime (GALAXY_TEST_XR_RUNTIME=harness, svc.xr's tests).
if((WIN32 OR (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)) AND TARGET nebula_vulkan_headers)
    target_sources(nebula_test_extension PRIVATE ${test_extension}/xr_fake_runtime.cpp)
    target_include_directories(nebula_test_extension SYSTEM PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../third_party/openxr/include)
    target_link_libraries(nebula_test_extension PRIVATE nebula_vulkan_headers ${CMAKE_DL_LIBS})
    if(WIN32)
        target_link_libraries(nebula_test_extension PRIVATE dxgi)
    endif()
endif()
# The game's switch (Game/Render/RenderPath.hpp, header only): the groups a plan's `paths` line names.
target_include_directories(nebula_test_extension PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../native/petari/include)
if(WIN32)
    target_link_libraries(nebula_test_extension PRIVATE shell32)
else()
    target_link_libraries(nebula_test_extension PRIVATE ${CMAKE_DL_LIBS})
endif()
target_compile_features(nebula_test_extension PRIVATE cxx_std_20)
if(MSVC)
    target_compile_options(nebula_test_extension PRIVATE /W4 ${NEBULA_WARNINGS_AS_ERRORS} /permissive- /EHsc)
endif()

# The plan's menu steps, with a host whose menu is the test's own.
galaxy_test(galaxy_harness_menu_tests SOURCES ${CMAKE_CURRENT_LIST_DIR}/tests/harness_menu_tests.cpp ${test_extension}/harness.cpp
    ${test_extension}/process_memory.cpp ${test_extension}/heap_callers.cpp LIBS galaxy_runtime_abi)
target_include_directories(galaxy_harness_menu_tests PRIVATE ${test_extension} ${CMAKE_CURRENT_LIST_DIR}/../../native/petari/include)

# The mod UI tests of tests/mods walked on the settings menu itself, with a stand-in for the game: their own plans, the
# harness in the extension above, the runner's own judge. Windows and Linux: the menu there has the MODS page's lists.
if(NOT APPLE AND NOT ANDROID)
    add_library(galaxy_menu_walk_mod MODULE ${CMAKE_CURRENT_LIST_DIR}/tests/menu_walk_mod.c)
    target_include_directories(galaxy_menu_walk_mod PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../native/include)
    if(MSVC)
        target_compile_options(galaxy_menu_walk_mod PRIVATE /O2 /GS-)
        target_link_options(galaxy_menu_walk_mod PRIVATE /NOENTRY /NODEFAULTLIB)
    else()
        target_link_options(galaxy_menu_walk_mod PRIVATE -nostdlib)
    endif()
    add_executable(galaxy_menu_walk ${CMAKE_CURRENT_LIST_DIR}/tests/menu_walk_tests.cpp)
    target_link_libraries(galaxy_menu_walk PRIVATE galaxy_render)
    target_compile_features(galaxy_menu_walk PRIVATE cxx_std_20)
    if(MSVC)
        target_compile_options(galaxy_menu_walk PRIVATE /W4 ${NEBULA_WARNINGS_AS_ERRORS} /permissive- /EHsc)
    endif()
    # The importer (crates/nebula-import, built by cargo: tools/gate/build_windows.ps1) beside the walk: a code mod's
    # import, and its consent screen, need it (tests/mods/consent/6401-import).
    set(NEBULA_IMPORTER_DLL "" CACHE FILEPATH "nebula_import.dll for the menu walk's import tests")
    set(galaxy_menu_walk_importer)
    if(NEBULA_IMPORTER_DLL)
        set(galaxy_menu_walk_importer --importer "${NEBULA_IMPORTER_DLL}")
    endif()
    add_test(NAME galaxy_menu_walk_tests COMMAND "${Python3_EXECUTABLE}" -X utf8 -I "${CMAKE_CURRENT_LIST_DIR}/tests/menu_walk_mods.py"
        --walk "$<TARGET_FILE:galaxy_menu_walk>" --extension "$<TARGET_FILE:nebula_test_extension>"
        --mod-library "$<TARGET_FILE:galaxy_menu_walk_mod>" --work "${CMAKE_CURRENT_BINARY_DIR}/test-work/menu-walk"
        ${galaxy_menu_walk_importer})
endif()

# The extension's data guard: a test run never touches a player's folders.
galaxy_test(galaxy_test_data_paths_tests SOURCES ${CMAKE_CURRENT_LIST_DIR}/tests/test_data_paths_tests.cpp ${rt}/hidden_start.cpp
    ${test_extension}/data_guard.cpp LIBS shell32)
target_include_directories(galaxy_test_data_paths_tests PRIVATE ${test_extension})

# The extension's work-folder policy holds for this test too: its folders are in the build's test-work.
galaxy_test(galaxy_player_input_tests SOURCES ${CMAKE_CURRENT_LIST_DIR}/tests/player_input_tests.cpp LIBS galaxy_render
    ARGS --settings "${CMAKE_CURRENT_BINARY_DIR}/test-work/settings" --crash-dumps "${CMAKE_CURRENT_BINARY_DIR}/test-work/crashes")
target_compile_definitions(galaxy_player_input_tests PRIVATE NEBULA_TEST_EXTENSION_FILE="$<TARGET_FILE:nebula_test_extension>"
    NEBULA_TEST_WORK="${CMAKE_CURRENT_BINARY_DIR}/test-work")
add_dependencies(galaxy_player_input_tests nebula_test_extension)
