# ----------------------------------------------------------------------------
# vpcore: headless C++17 core. No JUCE, no audio device, no GUI, no wall clock.
# ----------------------------------------------------------------------------

set(VPCORE_SOURCES
    src/AdsrEngine.cpp
    src/MidiFile.cpp
    src/Manifest.cpp
    src/Score.cpp
    src/Fft.cpp
    src/AudioFile.cpp
    src/FeatureExtractor.cpp
    src/FeatureDetector.cpp
    src/QFeatureExtractor.cpp
    src/WarpPath.cpp
    src/OfflineAligner.cpp
    src/SymbolicAligner.cpp
    src/WarpModel.cpp
    src/SyntheticGenerator.cpp
    src/Scenario.cpp
    src/LiveFollower.cpp
    src/CueRouter.cpp
    src/BpmSchedule.cpp
)

add_library(vpcore STATIC ${VPCORE_SOURCES})
add_library(vp::core ALIAS vpcore)

target_include_directories(vpcore
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_SOURCE_DIR}/third_party
)

# Third-party libs are linked PRIVATE so they never leak into the public surface
# (vpcore headers stay dependency-free and JUCE-free).
target_link_libraries(vpcore PRIVATE nlohmann_json::nlohmann_json pocketfft::pocketfft cycfi::q midifile::midifile)

if (VPCORE_WITH_MP3)
    target_compile_definitions(vpcore PRIVATE VPCORE_WITH_MP3=1)
endif()

target_compile_features(vpcore PUBLIC cxx_std_20)
