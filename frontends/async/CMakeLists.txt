# frontend server libraries
add_library(werewolf_server_async_lib STATIC ${CMAKE_CURRENT_SOURCE_DIR}/server.cpp)
target_link_libraries(werewolf_server_async_lib PRIVATE werewolf_core)

# frontend client libraries
add_library(werewolf_client_async_lib STATIC ${CMAKE_CURRENT_SOURCE_DIR}/client.cpp)
target_link_libraries(werewolf_client_async_lib PRIVATE werewolf_core)

# async server and async client
add_executable(werewolf_async_server ${CMAKE_CURRENT_SOURCE_DIR}/async_server.cpp)
target_link_libraries(werewolf_async_server PRIVATE werewolf_server_async_lib werewolf_async_backend)

add_executable(werewolf_async_client ${CMAKE_CURRENT_SOURCE_DIR}/async_client.cpp)
target_link_libraries(werewolf_async_client PRIVATE werewolf_client_async_lib werewolf_async_backend)
