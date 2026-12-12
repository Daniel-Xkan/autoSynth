FetchContent_Declare(Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.7.1
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(Catch2)

add_executable(AutoSynthTests
    ParameterListTests.cpp
    PresetTests.cpp
    EngineTests.cpp
    EngineUpgradeTests.cpp)

autosynth_link_shared_code(AutoSynthTests)
target_link_libraries(AutoSynthTests PRIVATE Catch2::Catch2WithMain)
target_compile_definitions(AutoSynthTests PRIVATE
    AUTOSYNTH_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
include(Catch)
catch_discover_tests(AutoSynthTests)
