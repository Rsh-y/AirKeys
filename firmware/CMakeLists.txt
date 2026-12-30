cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Keep local directory names out of compiler generated file paths.
if(DEFINED ENV{HOME})
    add_compile_options("-ffile-prefix-map=$ENV{HOME}=/home")
endif()
add_compile_options("-ffile-prefix-map=$ENV{IDF_PATH}=/esp-idf")
add_compile_options("-ffile-prefix-map=${CMAKE_CURRENT_LIST_DIR}=/airkeys/firmware")
project(airkeys)
