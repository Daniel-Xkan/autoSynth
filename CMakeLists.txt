cmake_minimum_required(VERSION 3.22)

project(AutoSynth VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(AUTOSYNTH_BUILD_TESTS "Build the AutoSynth unit tests" ON)

include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# JUCE: pinned release, fetched at configure time (no submodule needed).
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.15
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(AutoSynth
    COMPANY_NAME "autoSynth"
    PLUGIN_MANUFACTURER_CODE Atsy
    PLUGIN_CODE Asy1
    FORMATS VST3 AU Standalone
    PRODUCT_NAME "AutoSynth"
    IS_SYNTH TRUE
    NEEDS_MIDI_INPUT TRUE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    VST3_CATEGORIES Instrument Synth
    AU_MAIN_TYPE kAudioUnitType_MusicDevice
    MICROPHONE_PERMISSION_ENABLED FALSE)

target_sources(AutoSynth PRIVATE
    source/params/ParamSpec.cpp
    source/params/ParameterList.cpp
    source/dsp/Wavetable.cpp
    source/dsp/UserWavetable.cpp
    source/dsp/Tuning.cpp
    source/dsp/LfoShapes.cpp
    source/wavetable/FrameDsp.cpp
    source/wavetable/WavetableDocument.cpp
    source/wavetable/AudioSlicer.cpp
    source/engine/SynthEngine.cpp
    source/engine/Voice.cpp
    source/effects/EffectsChain.cpp
    source/preset/Preset.cpp
    source/plugin/PluginProcessor.cpp
    source/plugin/PluginEditor.cpp
    source/render/OfflineRender.cpp
    source/ai/AiTypes.cpp
    source/ai/HttpTransport.cpp
    source/ai/ClaudeProvider.cpp
    source/ai/MockProvider.cpp
    source/ai/PatchTools.cpp
    source/ai/Proposal.cpp
    source/ai/AiAgent.cpp
    source/ai/AiSettings.cpp
    source/ai/WavetableDescriber.cpp
    source/ui/Theme.cpp
    source/ui/Fonts.cpp
    source/ui/Format.cpp
    source/ui/ParamLayout.cpp
    source/ui/ModRoutes.cpp
    source/ui/ProposalSummary.cpp
    source/ui/PresetStore.cpp
    source/ui/EditorSession.cpp
    source/ui/LookAndFeel.cpp
    source/ui/Controls.cpp
    source/ui/MainPage.cpp
    source/ui/Header.cpp
    source/ui/ChatPanel.cpp
    source/ui/ModMatrixPage.cpp
    source/ui/PresetBrowser.cpp
    source/ui/SettingsPanel.cpp
    source/ui/KeysPanel.cpp
    source/ui/OutputScope.cpp
    source/ui/EditorRoot.cpp
    source/ui/draw/DrawMath.cpp
    source/ui/draw/DrawCanvas.cpp
    source/ui/wavetable/WavetableEditSession.cpp
    source/ui/wavetable/WavetablePanels.cpp
    source/ui/wavetable/WavetableEditor.cpp
    source/ui/lfo/LfoEditor.cpp)

# Embedded resources: Barlow (the only typeface in the UI, OFL) and the factory presets.
file(GLOB AUTOSYNTH_FACTORY_PRESETS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/presets/*.json)
juce_add_binary_data(AutoSynthData SOURCES
    resources/fonts/Barlow-Regular.ttf
    resources/fonts/Barlow-Medium.ttf
    resources/fonts/Barlow-SemiBold.ttf
    ${AUTOSYNTH_FACTORY_PRESETS})
set_target_properties(AutoSynthData PROPERTIES POSITION_INDEPENDENT_CODE ON)

target_include_directories(AutoSynth PUBLIC source)

target_compile_definitions(AutoSynth PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0)

if(APPLE)
    # Keychain storage of the user's API key (source/ai/AiSettings.cpp).
    target_link_libraries(AutoSynth PUBLIC "-framework Security")
endif()

target_link_libraries(AutoSynth
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        AutoSynthData
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)

# Writes the machine-readable parameter list (params/parameters.json).
# Helper for executables that reuse the plugin's shared code (tools and tests).
function(autosynth_link_shared_code target)
    target_link_libraries(${target} PRIVATE AutoSynth)
    target_include_directories(${target} PRIVATE
        $<TARGET_PROPERTY:AutoSynth,INCLUDE_DIRECTORIES>)
    target_compile_definitions(${target} PRIVATE
        $<TARGET_PROPERTY:AutoSynth,COMPILE_DEFINITIONS>)
endfunction()

add_executable(AutoSynthParamExport tools/export_params.cpp)
autosynth_link_shared_code(AutoSynthParamExport)

add_executable(AutoSynthRender tools/render_preset.cpp)
autosynth_link_shared_code(AutoSynthRender)
set_target_properties(AutoSynthRender PROPERTIES OUTPUT_NAME autosynth_render)
set_target_properties(AutoSynthParamExport PROPERTIES OUTPUT_NAME autosynth_param_export)

# AI harness: prompt -> model -> proposal -> preset JSON + rendered WAV (docs/AI.md).
add_executable(AutoSynthAI tools/ai_harness.cpp)
autosynth_link_shared_code(AutoSynthAI)
target_link_libraries(AutoSynthAI PRIVATE AutoSynthAiListen)
set_target_properties(AutoSynthAI PROPERTIES OUTPUT_NAME autosynth_ai)

# Renders the editor to PNGs in light and dark (design review, CI); see tools/ui_snapshot.cpp.
add_executable(AutoSynthUiSnapshot tools/ui_snapshot.cpp)
autosynth_link_shared_code(AutoSynthUiSnapshot)
set_target_properties(AutoSynthUiSnapshot PROPERTIES OUTPUT_NAME autosynth_ui_snapshot)

add_custom_target(export_params
    COMMAND AutoSynthParamExport ${CMAKE_SOURCE_DIR}/params/parameters.json
    DEPENDS AutoSynthParamExport
    COMMENT "Writing params/parameters.json from the parameter list")

if(AUTOSYNTH_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# Sound analysis library and autosynth_analyze tool (analysis/).
add_subdirectory(analysis)

# The AI's ears: SoundListener backed by the analysis library (analyze_sound tool, listen-and-
# refine loop, reference clips). Separate from the AutoSynth shared code because the analysis
# library itself links that code; the AI core only sees the SoundListener interface.
add_library(AutoSynthAiListen STATIC source/ai/listen/AnalysisListener.cpp
    source/wavetable/PitchDetect.cpp)  # the wavetable editor's pitch detection (YIN from the analysis library)
target_link_libraries(AutoSynthAiListen
    PUBLIC
        AutoSynthAnalysis
    PRIVATE
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
# The editor's chat panel gives the AI these ears (EditorSession). AutoSynthAnalysis links the
# shared code in turn; CMake repeats the static libraries on the link line to resolve the cycle.
target_link_libraries(AutoSynth PRIVATE AutoSynthAiListen)
