# Vendored, permissively licensed single-header dependencies. Committed and
# pinned so builds need no network and golden behaviour is bit-locked. (The deep
# project path also exceeds Windows MAX_PATH for full-repo FetchContent clones.)
#
#   nlohmann/json v3.11.3  (MIT)        -> nlohmann/json.hpp
#   doctest       v2.4.11  (MIT)        -> doctest/doctest.h
#   pocketfft              (BSD-3)      -> pocketfft/pocketfft_hdronly.h
#   dr_libs                (public dom) -> dr_libs/*
#   cycfi/q + infra        (BSL-1.0)    -> q/q/* , q/infra/*  (header-only DSP;
#                                          q_lib depends on cycfi/infra, both vendored)
#   craigsapp/midifile     (BSD-2)      -> midifile/*  (multi-file SMF parser, built
#                                          as a static lib; CLI-only Options.* omitted)

add_library(nlohmann_json INTERFACE)
add_library(nlohmann_json::nlohmann_json ALIAS nlohmann_json)
target_include_directories(nlohmann_json INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

add_library(doctest INTERFACE)
add_library(doctest::doctest ALIAS doctest)
target_include_directories(doctest INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

add_library(pocketfft INTERFACE)
add_library(pocketfft::pocketfft ALIAS pocketfft)
target_include_directories(pocketfft INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

# Cycfi Q (q_lib) + its dependency infra. Both header trees live under q/ so the
# single include dir resolves <q/...> and <infra/...>.
add_library(cycfi_q INTERFACE)
add_library(cycfi::q ALIAS cycfi_q)
target_include_directories(cycfi_q INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/q)
target_compile_features(cycfi_q INTERFACE cxx_std_20)

# Craig Sapp's midifile (BSD-2). Multi-file, so it builds as a small static lib
# (CLI-only Options.* omitted). Compiled with warnings off and without /permissive-
# so the vendored sources don't have to satisfy our strict flags.
add_library(midifile STATIC
    midifile/src/Binasc.cpp
    midifile/src/MidiMessage.cpp
    midifile/src/MidiEvent.cpp
    midifile/src/MidiEventList.cpp
    midifile/src/MidiFile.cpp
)
add_library(midifile::midifile ALIAS midifile)
target_include_directories(midifile PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/midifile/include)
target_compile_features(midifile PUBLIC cxx_std_17)
if (MSVC)
    target_compile_options(midifile PRIVATE /W0 /permissive)
else()
    target_compile_options(midifile PRIVATE -w)
endif()
