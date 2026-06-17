# Vendored, permissively licensed single-header dependencies. Committed and
# pinned so builds need no network and golden behaviour is bit-locked. (The deep
# project path also exceeds Windows MAX_PATH for full-repo FetchContent clones.)
#
#   nlohmann/json v3.11.3  (MIT)        -> nlohmann/json.hpp
#   doctest       v2.4.11  (MIT)        -> doctest/doctest.h
#   pffft                  (BSD-like)   -> pffft/*        (added in M2)
#   dr_libs                (public dom) -> dr_libs/*      (added in M2)

add_library(nlohmann_json INTERFACE)
add_library(nlohmann_json::nlohmann_json ALIAS nlohmann_json)
target_include_directories(nlohmann_json INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})

add_library(doctest INTERFACE)
add_library(doctest::doctest ALIAS doctest)
target_include_directories(doctest INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
