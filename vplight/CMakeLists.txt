# ----------------------------------------------------------------------------
# vplight: the JUCE shell. Thin wiring of vpcore to real audio I/O, OSC, GUI.
# JUCE is expected at a SHORT path (default C:/juce) because the project's own
# deep path would push JUCE's bundled SDK paths past Windows MAX_PATH. Override
# with -DJUCE_PATH=... pointing at a JUCE checkout.
# ----------------------------------------------------------------------------

set(JUCE_PATH "C:/juce" CACHE PATH "Path to a JUCE checkout")

if (NOT EXISTS "${JUCE_PATH}/CMakeLists.txt")
    message(WARNING
        "JUCE not found at ${JUCE_PATH}; skipping vplight. "
        "Clone JUCE (e.g. git clone --depth 1 --branch 8.0.4 "
        "https://github.com/juce-framework/JUCE.git C:/juce) or pass -DJUCE_PATH=...")
    return()
endif()

add_subdirectory(${JUCE_PATH} ${CMAKE_BINARY_DIR}/juce-build)

juce_add_gui_app(vplight
    PRODUCT_NAME "Violin Phase Lighting"
    VERSION 0.1.0
)

target_sources(vplight PRIVATE
    Source/Main.cpp
    Source/MainComponent.cpp
    Source/AudioPipeline.cpp
    Source/AudioSimRunner.cpp
)

target_compile_definitions(vplight PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_APPLICATION_NAME_STRING="Violin Phase Lighting"
    JUCE_APPLICATION_VERSION_STRING="0.1.0"
)

target_link_libraries(vplight PRIVATE
    vpcore
    juce::juce_audio_utils
    juce::juce_audio_devices
    juce::juce_audio_basics
    juce::juce_osc
    juce::juce_gui_basics
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)
