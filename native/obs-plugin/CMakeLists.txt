find_package(libobs REQUIRED)
find_package(obs-frontend-api REQUIRED)

add_library(obs-easybroadcast MODULE
  src/plugin_main.cpp
  src/obs_production_backend.cpp
)
set_target_properties(obs-easybroadcast PROPERTIES
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

target_link_libraries(obs-easybroadcast PRIVATE
  easybroadcast_core
  OBS::libobs
  OBS::obs-frontend-api
  ole32
  oleaut32
  strmiids
)

eb_apply_warnings(obs-easybroadcast)
