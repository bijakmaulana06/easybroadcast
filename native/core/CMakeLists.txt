set(EB_CORE_SOURCES
  src/crypto.cpp
  src/frame_codec.cpp
  src/protocol.cpp
  src/contract_validator.cpp
  src/handshake.cpp
  src/command_dispatcher.cpp
  src/production_backend.cpp
  src/mock_production_backend.cpp
  src/clock.cpp
)

if(WIN32)
  list(APPEND EB_CORE_SOURCES
    src/win32/win32_security.cpp
    src/win32/secure_token_store.cpp
    src/win32/named_pipe_server.cpp
  )
else()
  list(APPEND EB_CORE_SOURCES src/posix/unix_socket_server_stub.cpp)
endif()

add_library(easybroadcast_core STATIC ${EB_CORE_SOURCES})
target_include_directories(easybroadcast_core PUBLIC src)
target_link_libraries(easybroadcast_core PUBLIC eb_jsoncons)
if(WIN32)
  target_link_libraries(easybroadcast_core PUBLIC bcrypt advapi32)
endif()
eb_apply_warnings(easybroadcast_core)
