cmake_minimum_required(VERSION 3.21)
project(GlooInstalledExamples LANGUAGES CXX)

# Only the installed target should supply Gloo's include directories.
find_package(Gloo CONFIG REQUIRED NO_DEFAULT_PATH)
set(CMAKE_CXX_STANDARD 20)
add_subdirectory(../../examples examples)
