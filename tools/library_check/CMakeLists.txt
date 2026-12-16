# Proves that the OpenSKP C++ library (what the plugin uses) gives the same numbers as
# tests/expected/*.json (made with the Python package). See README.md in this folder.
cmake_minimum_required(VERSION 3.21)
project(openskp_library_check CXX C)

set(OPENSKP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(OPENSKP_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(OPENSKP_ENABLE_GLTF OFF CACHE BOOL "" FORCE)
set(OPENSKP_ENABLE_FRAGMENTS OFF CACHE BOOL "" FORCE)

set(OPENSKP_CPP_DIR "" CACHE PATH "A local openskp/packages/cpp folder; empty downloads the pinned release")
if(OPENSKP_CPP_DIR)
  add_subdirectory("${OPENSKP_CPP_DIR}" openskp)
else()
  include(FetchContent)
  FetchContent_Declare(
    openskp
    GIT_REPOSITORY https://github.com/iamahsanmehmood/openskp.git
    GIT_TAG cpp-v1.10.0
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR packages/cpp
  )
  FetchContent_MakeAvailable(openskp)
endif()

add_executable(library_check library_check.cpp)
target_link_libraries(library_check PRIVATE OpenSkp::OpenSkp)
