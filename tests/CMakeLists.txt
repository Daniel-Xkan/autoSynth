FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.7.1
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(Catch2)

add_executable(AutoSynthTests
    ParameterListTests.cpp
    PresetTests.cpp
    EngineTests.cpp
    AiTests.cpp
    UiTests.cpp)

autosynth_link_shared_code(AutoSynthTests)
target_link_libraries(AutoSynthTests PRIVATE Catch2::Catch2WithMain)
target_compile_definitions(AutoSynthTests PRIVATE
    AUTOSYNTH_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
include(Catch)
catch_discover_tests(AutoSynthTests)

# End-to-end harness run with the scripted mock provider (offline, no key):
# prompt + refinement -> tool calls -> proposals -> preset JSON + rendered WAV.
set(AI_HARNESS_OUT ${CMAKE_BINARY_DIR}/ai-test-out)
add_test(NAME ai_harness_mock_roundtrip
    COMMAND AutoSynthAI --mock-script ${CMAKE_SOURCE_DIR}/tests/data/mock_session.json
            --out ${AI_HARNESS_OUT} --name mock_pad --hold 0.5 --tail 0.5
            "a slow evolving vocal pad" "darker"
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(ai_harness_mock_roundtrip PROPERTIES FIXTURES_SETUP ai_harness)
add_test(NAME ai_harness_mock_outputs
    COMMAND ${CMAKE_COMMAND} -E sha256sum ${AI_HARNESS_OUT}/mock_pad.json ${AI_HARNESS_OUT}/mock_pad.wav ${AI_HARNESS_OUT}/mock_pad.log.json)
set_tests_properties(ai_harness_mock_outputs PROPERTIES FIXTURES_REQUIRED ai_harness)

# Renders the editor in every state, light and dark (headless; also the design-review screenshots).
add_test(NAME ui_snapshots
    COMMAND AutoSynthUiSnapshot --out ${CMAKE_BINARY_DIR}/ui-snapshots)
