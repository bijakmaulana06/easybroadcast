cmake_minimum_required(VERSION 3.28)
project(obs_sdk_probe VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(libobs REQUIRED)
find_package(obs-frontend-api REQUIRED)

add_library(obs-sdk-probe MODULE probe_module.cpp)

if(TARGET OBS::libobs)
  target_link_libraries(obs-sdk-probe PRIVATE OBS::libobs)
else()
  message(FATAL_ERROR "Expected CMake target OBS::libobs was not exported by libobsConfig.cmake")
endif()

if(TARGET OBS::obs-frontend-api)
  target_link_libraries(obs-sdk-probe PRIVATE OBS::obs-frontend-api)
elseif(TARGET OBS::frontend-api)
  target_link_libraries(obs-sdk-probe PRIVATE OBS::frontend-api)
else()
  message(FATAL_ERROR "Expected CMake target OBS::obs-frontend-api or OBS::frontend-api was not exported")
endif()

if(MSVC)
  target_compile_options(obs-sdk-probe PRIVATE /W4 /WX /utf-8)
endif()
