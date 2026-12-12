# Sound analysis library (offline render + measurements + reference comparison) and its CLI.
# Groundwork for phase 4 (the AI hears its result). Depends on the engine through the
# AutoSynth shared-code target; nothing in the plugin, engine or AI layer depends on it.

add_library(AutoSynthAnalysis STATIC
    source/analysis/AudioClip.cpp
    source/analysis/OfflineRender.cpp
    source/analysis/SoundFeatures.cpp
    source/analysis/Comparison.cpp
    source/analysis/AnalysisJson.cpp)

target_include_directories(AutoSynthAnalysis PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/source
    $<TARGET_PROPERTY:AutoSynth,INCLUDE_DIRECTORIES>)
target_compile_definitions(AutoSynthAnalysis PUBLIC
    $<TARGET_PROPERTY:AutoSynth,COMPILE_DEFINITIONS>)
target_link_libraries(AutoSynthAnalysis
    PUBLIC
        AutoSynth
    PRIVATE
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

add_executable(AutoSynthAnalyze tools/autosynth_analyze.cpp)
target_link_libraries(AutoSynthAnalyze PRIVATE AutoSynthAnalysis)
set_target_properties(AutoSynthAnalyze PROPERTIES
    OUTPUT_NAME autosynth_analyze
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})

if(AUTOSYNTH_BUILD_TESTS AND TARGET Catch2::Catch2WithMain)
    add_executable(AutoSynthAnalysisTests tests/AnalysisTests.cpp)
    target_link_libraries(AutoSynthAnalysisTests PRIVATE AutoSynthAnalysis Catch2::Catch2WithMain)
    target_compile_definitions(AutoSynthAnalysisTests PRIVATE
        AUTOSYNTH_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    FetchContent_GetProperties(Catch2 SOURCE_DIR analysis_catch2_src)
    list(APPEND CMAKE_MODULE_PATH ${analysis_catch2_src}/extras)
    include(Catch)
    catch_discover_tests(AutoSynthAnalysisTests TEST_PREFIX "analysis: ")
endif()
