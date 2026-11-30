add_library(eb_test_support INTERFACE)
target_include_directories(eb_test_support INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(eb_test_support INTERFACE easybroadcast_core)
target_compile_definitions(eb_test_support INTERFACE
  EB_SCHEMAS_DIR="${EB_CONTRACTS_DIR}/schemas"
  EB_FIXTURES_DIR="${EB_CONTRACTS_DIR}/fixtures")

function(eb_add_test name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE eb_test_support)
  eb_apply_warnings(${name})
  add_test(NAME ${name} COMMAND ${name})
endfunction()

eb_add_test(crypto_test)
eb_add_test(frame_codec_test)
eb_add_test(contract_fixtures_test)
eb_add_test(handshake_dispatcher_test)
eb_add_test(production_backend_test)
if(WIN32)
  eb_add_test(win32_security_test)
endif()
