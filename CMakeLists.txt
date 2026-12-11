cmake_minimum_required(VERSION 3.24)
project(Looper VERSION 0.1.0 LANGUAGES CXX)

option(LOOPER_BUILD_APP "Build the Windows JUCE application" ON)

add_library(loop_engine src/LoopEngine.cpp src/Metronome.cpp)
target_include_directories(loop_engine PUBLIC src)
target_compile_features(loop_engine PUBLIC cxx_std_17)

include(CTest)
if(BUILD_TESTING)
    add_executable(loop_engine_tests tests/LoopEngineTests.cpp)
    target_link_libraries(loop_engine_tests PRIVATE loop_engine)
    add_test(NAME loop_engine COMMAND loop_engine_tests)
endif()

if(LOOPER_BUILD_APP)
    if(NOT WIN32)
        message(FATAL_ERROR "The ASIO prototype requires Windows. Use -DLOOPER_BUILD_APP=OFF for engine tests.")
    endif()

    include(FetchContent)
    FetchContent_Declare(JUCE
        GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
        GIT_TAG 8.0.12
        GIT_SHALLOW TRUE)
    FetchContent_Declare(signalsmith-stretch
        GIT_REPOSITORY https://github.com/Signalsmith-Audio/signalsmith-stretch.git
        GIT_TAG 1.4.0
        GIT_SHALLOW TRUE
        GIT_SUBMODULES "")
    FetchContent_MakeAvailable(JUCE signalsmith-stretch)
    FetchContent_GetProperties(signalsmith-linear)
    set_property(TARGET signalsmith-stretch signalsmith-linear PROPERTY SYSTEM TRUE)

    juce_add_gui_app(looper PRODUCT_NAME "Looper")
    target_sources(looper PRIVATE src/Main.cpp src/EffectSlot.cpp src/MidiSetup.cpp src/ProjectConfig.cpp src/LoopTranspose.cpp)
    target_compile_definitions(looper PRIVATE JUCE_ASIO=1 JUCE_PLUGINHOST_VST3=1
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
    target_link_libraries(looper PRIVATE loop_engine signalsmith-stretch juce::juce_audio_utils
        juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
    add_custom_command(TARGET looper POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/track-icons" "$<TARGET_FILE_DIR:looper>/track-icons"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:looper>/third-party"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${signalsmith-stretch_SOURCE_DIR}/LICENSE.txt" "$<TARGET_FILE_DIR:looper>/third-party/Signalsmith-Stretch.txt"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${signalsmith-linear_SOURCE_DIR}/LICENSE.txt" "$<TARGET_FILE_DIR:looper>/third-party/Signalsmith-Linear.txt"
        VERBATIM)
endif()
