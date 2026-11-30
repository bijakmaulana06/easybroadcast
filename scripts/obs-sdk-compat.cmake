# Narrow compatibility rule for upstream OBS Studio 32.1.2 under MSVC 14.52+:
# Suppresses ONLY warning C4244 (double-to-bool return conversion at libobs/obs-properties.c:1252)
# on that single upstream translation unit without modifying OBS source files, while keeping
# /W3 + /WX active for all other warnings and translation units.
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _eb_apply_obs_32_1_2_msvc_c4244_compat)

function(_eb_apply_obs_32_1_2_msvc_c4244_compat)
  if(MSVC AND TARGET libobs)
    set_source_files_properties(
      "${CMAKE_SOURCE_DIR}/libobs/obs-properties.c"
      TARGET_DIRECTORY libobs
      PROPERTIES COMPILE_OPTIONS "/wd4244"
    )
  endif()
endfunction()
