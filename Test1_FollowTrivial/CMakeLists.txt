# ----------------------------------------------------------------------------
# Test1_FollowTrivial: a minimal JUCE GUI app that verifies the note-following
# chain in the trivial (time-aligned) case. Reuses vpcore plus a handful of
# vplight source/headers (SimPlayer, AudioSimRunner, ScoreView, LaneVisualiser,
# ViolinOutputSink). JUCE is expected at a SHORT path (see vplight/CMakeLists.txt).
# ----------------------------------------------------------------------------

set(JUCE_PATH "C:/juce" CACHE PATH "Path to a JUCE checkout")

if (NOT EXISTS "${JUCE_PATH}/CMakeLists.txt")
    message(WARNING
        "JUCE not found at ${JUCE_PATH}; skipping Test1_FollowTrivial. "
        "Clone JUCE (e.g. git clone --depth 1 --branch 8.0.4 "
        "https://github.com/juce-framework/JUCE.git C:/juce) or pass -DJUCE_PATH=...")
    return()
endif()

# JUCE may already have been added by vplight; only pull it in once.
if (NOT COMMAND juce_add_gui_app)
    add_subdirectory(${JUCE_PATH} ${CMAKE_BINARY_DIR}/juce-build)
endif()

juce_add_gui_app(Test1_FollowTrivial
    PRODUCT_NAME "Test1 Follow Trivial"
    VERSION 0.1.0
)

target_sources(Test1_FollowTrivial PRIVATE
    Source/Main.cpp
    Source/MainComponent.cpp
    # Reused from vplight (the detector->follower offline runner).
    ${CMAKE_CURRENT_SOURCE_DIR}/../vplight/Source/AudioSimRunner.cpp
)

# Resolve the reused vplight headers (SimPlayer.h, ScoreView.h, LaneVisualiser.h,
# ViolinOutputSink.h, AudioSimRunner.h, MidiOutputSink.h, OscOutputSink.h).
target_include_directories(Test1_FollowTrivial PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/Source
    ${CMAKE_CURRENT_SOURCE_DIR}/../vplight/Source
)

target_compile_definitions(Test1_FollowTrivial PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_APPLICATION_NAME_STRING="Test1 Follow Trivial"
    JUCE_APPLICATION_VERSION_STRING="0.1.0"
)

target_link_libraries(Test1_FollowTrivial PRIVATE
    vpcore
    juce::juce_audio_utils
    juce::juce_audio_devices
    juce::juce_audio_basics
    juce::juce_osc
    juce::juce_gui_basics
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)
