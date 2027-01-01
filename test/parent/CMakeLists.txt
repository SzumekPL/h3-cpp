# Configured by ctest: a project that adds this one as a subdirectory keeps its own options, also those named like H3's.
cmake_minimum_required(VERSION 3.24)
project(h3_cpp_parent LANGUAGES C CXX)

set(names BUILD_SHARED_LIBS BUILD_BENCHMARKS BUILD_FUZZERS BUILD_FILTERS BUILD_GENERATORS ENABLE_DOCS ENABLE_FORMAT ENABLE_LINTING)
foreach(name ${names})
    option(${name} "" ON)
endforeach()
add_subdirectory(../.. h3_cpp)
foreach(name ${names})
    if(NOT ${name})
        message(SEND_ERROR "${name} was switched off")
    endif()
endforeach()
if(TARGET format) # made by ENABLE_FORMAT: it would rewrite H3's sources before every build
    message(SEND_ERROR "the options of this project reached H3")
endif()
