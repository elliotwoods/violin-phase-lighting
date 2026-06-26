cmake_minimum_required(VERSION 3.24)
project(violin_phase_lighting LANGUAGES CXX)

# ----------------------------------------------------------------------------
# Options
# ----------------------------------------------------------------------------
option(VPCORE_BUILD_TESTS "Build vpcore unit/integration tests" ON)
option(VPLIGHT_BUILD_APP  "Build the JUCE shell application (vplight)" OFF)
option(TEST1_BUILD_APP    "Build the Test1_FollowTrivial verification app" OFF)
option(VPCORE_WITH_MP3    "Enable MP3 decoding in AudioFile (dr_mp3)" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

# Determinism: golden tests rely on precise float semantics. Never /fp:fast.
if (MSVC)
    # /FS lets parallel cl.exe instances share one PDB (RelWithDebInfo uses /Zi).
    add_compile_options(/W4 /permissive- /utf-8 /fp:precise /FS)
else()
    add_compile_options(-Wall -Wextra)
endif()

include(FetchContent)

add_subdirectory(third_party)
add_subdirectory(vpcore)

if (VPCORE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if (VPLIGHT_BUILD_APP)
    add_subdirectory(vplight)
endif()

# Added after vplight so, when both are on, vplight brings JUCE in first and
# Test1_FollowTrivial reuses it (its add_subdirectory(JUCE) is guarded).
if (TEST1_BUILD_APP)
    add_subdirectory(Test1_FollowTrivial)
endif()
