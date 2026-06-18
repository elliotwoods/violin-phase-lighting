# ----------------------------------------------------------------------------
# vpcore tests (doctest). Headless and deterministic — no audio hardware, no
# user input, no wall clock.
# ----------------------------------------------------------------------------

set(VPCORE_TEST_SOURCES
    test_main.cpp
    test_adsr.cpp
    test_midi.cpp
    test_score.cpp
    test_fft.cpp
    test_audio.cpp
    test_features.cpp
    test_qdetector.cpp
    test_aligner.cpp
    test_scenario.cpp
    test_follower.cpp
    test_endtoend.cpp
    test_integration.cpp
)

add_executable(vpcore_tests ${VPCORE_TEST_SOURCES})
target_link_libraries(vpcore_tests PRIVATE vpcore doctest::doctest)

# doctest specialises std::tuple, which the latest MSVC flags under C5285. Harmless.
if (MSVC)
    target_compile_options(vpcore_tests PRIVATE /wd5285)
endif()

# Tests that read the real corpus need its absolute path. The corpus lives at the
# project root alongside "Source MIDI", "Lighting", "Source audio".
target_compile_definitions(vpcore_tests PRIVATE
    VP_CORPUS_DIR="${CMAKE_SOURCE_DIR}"
)

# Register the whole suite as one ctest entry (vendored doctest has no discovery
# helper). Individual cases are still selectable via --test-case=... when running
# the executable directly.
add_test(NAME vpcore_tests COMMAND vpcore_tests)
