cmake_minimum_required(VERSION 3.16)
project(colony_sim VERSION 0.0.1 LANGUAGES C CXX)
set(COLONY_VERSION_LABEL "0.0.1.alpha.7")
set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(DEFINED ENV{TERMUX_VERSION})
  set(_COLONY_SDL_DEFAULT OFF)
else()
  set(_COLONY_SDL_DEFAULT ON)
endif()
option(COLONY_BUILD_SDL "构建原生 SDL2 前端插件" ${_COLONY_SDL_DEFAULT})
option(COLONY_BUILD_SDL3 "构建原生 SDL3 前端插件（需 SDL3 + SDL3_ttf）" OFF)
option(COLONY_BUILD_TESTS "构建逻辑/协议回归测试" ON)
option(COLONY_BUILD_DUMP "构建帧快照导出工具" ON)
option(COLONY_BUILD_SERVER "构建 HTTP 后端（前后端结构）" ON)

# ---------- 内嵌 Lua 5.4.6 核心（MIT，进程内沙箱） ----------
file(GLOB COLONY_LUA_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua/*.c)
add_library(colony_lua STATIC ${COLONY_LUA_SRCS})
target_include_directories(colony_lua PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua)
set_target_properties(colony_lua PROPERTIES C_STANDARD 99)

# ---------- 核心静态库：完全不依赖 SDL / 浏览器 ----------
add_library(colony_core STATIC
  src/core/World.cpp src/core/Sim.cpp src/core/Names.cpp src/core/Frame.cpp src/core/FrameDelta.cpp
  src/core/Frontend.cpp src/core/App.cpp src/core/Session.cpp src/core/capi.cpp
  src/core/Tuning.cpp src/core/LuaTuning.cpp src/core/Loader.cpp)
target_include_directories(colony_core PUBLIC include ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua)
target_link_libraries(colony_core PUBLIC colony_lua)

# ---------- 原生 SDL2 前端 ----------
if(COLONY_BUILD_SDL)
  find_package(SDL2 REQUIRED)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SDL2_TTF REQUIRED SDL2_ttf)
  add_executable(colony
    frontends/sdl/Art.cpp frontends/sdl/Render.cpp
    frontends/sdl/SDLFrontend.cpp frontends/sdl/main.cpp)
  target_include_directories(colony PRIVATE ${SDL2_INCLUDE_DIRS} ${SDL2_TTF_INCLUDE_DIRS})
  target_link_libraries(colony PRIVATE colony_core ${SDL2_LIBRARIES} ${SDL2_TTF_LIBRARIES})
endif()

# ---------- 原生 SDL3 前端（与 SDL2 插件并存，独立命名空间） ----------
if(COLONY_BUILD_SDL3)
  find_package(SDL3 3.4.0 REQUIRED CONFIG)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(SDL3_TTF REQUIRED SDL3_ttf)
  add_executable(colony_sdl3
    frontends/sdl3/Art.cpp frontends/sdl3/Render.cpp
    frontends/sdl3/SDLFrontend.cpp frontends/sdl3/main.cpp)
  target_include_directories(colony_sdl3 PRIVATE ${SDL3_TTF_INCLUDE_DIRS})
  target_link_libraries(colony_sdl3 PRIVATE colony_core SDL3::SDL3 ${SDL3_TTF_LIBRARIES})
endif()

if(COLONY_BUILD_TESTS)
  add_executable(colony_tests tests/Tests.cpp)
  target_link_libraries(colony_tests PRIVATE colony_core)
  add_executable(colony_ws_protocol_test tests/ws_protocol.cpp)
  add_executable(colony_delta_protocol_test tests/delta_protocol.cpp)
  target_link_libraries(colony_delta_protocol_test PRIVATE colony_core)
  add_executable(colony_tuning_test tests/tuning_test.cpp)
  target_link_libraries(colony_tuning_test PRIVATE colony_core)
  add_executable(colony_loader_test tests/loader_test.cpp)
  target_link_libraries(colony_loader_test PRIVATE colony_core)
  enable_testing()
  add_test(NAME logic_and_protocol COMMAND colony_tests)
  add_test(NAME ws_protocol COMMAND colony_ws_protocol_test)
  add_test(NAME frame_delta COMMAND colony_delta_protocol_test)
  add_test(NAME tuning_runtime COMMAND colony_tuning_test)
  add_test(NAME loader_base COMMAND colony_loader_test)
endif()

if(COLONY_BUILD_DUMP)
  add_executable(colony_dump tools/dump_frame.cpp)
  target_link_libraries(colony_dump PRIVATE colony_core)
endif()

if(COLONY_BUILD_SERVER AND UNIX)
  add_executable(colony_server
    frontends/net/NetworkFrontend.cpp frontends/net/server.cpp)
  target_link_libraries(colony_server PRIVATE colony_core)
endif()

# HTTP 后端请走 `make server`；备选 WASM 整体编译请走 `make wasm`（需 emcc）
