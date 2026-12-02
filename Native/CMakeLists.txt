cmake_minimum_required(VERSION 3.22)

project(AIMasteringStudio VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

option(BUILD_JUCE_PLUGIN "Build VST3 and Standalone JUCE plugin targets" ON)
option(ENABLE_ONNXRUNTIME "Enable ONNX Runtime C++ inference backend" OFF)
option(COPY_VST3_AFTER_BUILD "Copy built VST3 to system Common Files folder (requires elevated privileges on Windows)" OFF)
set(JUCE_DIR "" CACHE PATH "Optional path to local JUCE 8 source tree (if empty, uses FetchContent)")
set(ONNXRUNTIME_DIR "" CACHE PATH "Path to ONNX Runtime C++ SDK root (containing include/ and lib/)")

# ==============================================================================
# Standalone Headless C++ Test Executables (zero JUCE dependency)
# ==============================================================================
add_executable(AIMasterDspTests
    Tests/DspUnitTests.cpp
)
target_include_directories(AIMasterDspTests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Source)

add_executable(AIMasterStabilityTest
    Tests/LongDurationStabilityTest.cpp
)
target_include_directories(AIMasterStabilityTest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/Source)

if(MSVC)
    target_compile_options(AIMasterDspTests PRIVATE /W4 /utf-8 $<$<CONFIG:Release>:/O2>)
    target_compile_options(AIMasterStabilityTest PRIVATE /W4 /utf-8 $<$<CONFIG:Release>:/O2>)
else()
    target_compile_options(AIMasterDspTests PRIVATE -Wall -Wextra -O2 -pthread)
    target_compile_options(AIMasterStabilityTest PRIVATE -Wall -Wextra -O2 -pthread)
endif()

if(WIN32)
    target_link_libraries(AIMasterStabilityTest PRIVATE psapi winmm)
endif()

# ==============================================================================
# JUCE 8 Plugin (VST3 + Standalone Windows App)
# ==============================================================================
if(BUILD_JUCE_PLUGIN)
    if(JUCE_DIR AND EXISTS "${JUCE_DIR}/CMakeLists.txt")
        add_subdirectory("${JUCE_DIR}" JUCE EXCLUDE_FROM_ALL)
    else()
        include(FetchContent)
        FetchContent_Declare(
            JUCE
            GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
            GIT_TAG 8.0.4
            GIT_SHALLOW TRUE
        )
        FetchContent_MakeAvailable(JUCE)
    endif()

    juce_add_plugin(AIMasteringStudio
        COMPANY_NAME "AI Mastering Studio"
        PLUGIN_MANUFACTURER_CODE AIMS
        PLUGIN_CODE Aim2
        FORMATS VST3 Standalone
        PRODUCT_NAME "AI Mastering Studio"
        IS_SYNTH FALSE
        NEEDS_MIDI_INPUT FALSE
        NEEDS_MIDI_OUTPUT FALSE
        IS_MIDI_EFFECT FALSE
        EDITOR_WANTS_KEYBOARD_FOCUS FALSE
        COPY_PLUGIN_AFTER_BUILD ${COPY_VST3_AFTER_BUILD}
        VST3_CATEGORIES "Fx" "Mastering" "Dynamics"
    )

    target_sources(AIMasteringStudio
        PRIVATE
            Source/PluginProcessor.cpp
            Source/PluginProcessor.h
            Source/PluginEditor.cpp
            Source/PluginEditor.h
    )

    target_include_directories(AIMasteringStudio
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/Source
    )

    target_compile_definitions(AIMasteringStudio
        PUBLIC
            AI_MASTER_HAS_JUCE=1
            JUCE_WEB_BROWSER=0
            JUCE_USE_CURL=0
            JUCE_VST3_CAN_REPLACE_VST2=0
            JUCE_DISPLAY_SPLASH_SCREEN=0
    )

    target_link_libraries(AIMasteringStudio
        PRIVATE
            juce::juce_audio_utils
            juce::juce_dsp
            juce::juce_gui_extra
        PUBLIC
            juce::juce_recommended_config_flags
            juce::juce_recommended_lto_flags
            juce::juce_recommended_warning_flags
    )

    if(MSVC)
        target_compile_options(AIMasteringStudio PRIVATE /utf-8)
    endif()

    if(ENABLE_ONNXRUNTIME AND ONNXRUNTIME_DIR)
        target_compile_definitions(AIMasteringStudio PRIVATE HAS_ONNXRUNTIME=1)
        target_include_directories(AIMasteringStudio PRIVATE "${ONNXRUNTIME_DIR}/include")
        find_library(ONNXRUNTIME_LIB NAMES onnxruntime HINTS "${ONNXRUNTIME_DIR}/lib" REQUIRED)
        target_link_libraries(AIMasteringStudio PRIVATE ${ONNXRUNTIME_LIB})
    endif()
endif()
