cmake_minimum_required(VERSION 3.16)
project(psp-nou-host C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# PPSSPP translation code, unchanged (HOST-04). The shim headers supply what it includes.
add_library(ppsspp_inet STATIC third_party/ppsspp/Core/HLE/NetInetConstants.cpp)
target_include_directories(ppsspp_inet PUBLIC third_party/ppsspp_shim third_party/ppsspp)

add_library(pnou_core STATIC
  src/bridge.cpp
  src/ctl_server.cpp
  src/link_tcp.cpp
  src/log.cpp
  src/netinfo.cpp
  src/resolver.cpp
  src/sockets.cpp
  src/wire.cpp
  src/xlat.cpp)
target_include_directories(pnou_core PUBLIC src ../proto)
target_link_libraries(pnou_core PUBLIC ppsspp_inet)
find_package(Threads REQUIRED)
target_link_libraries(pnou_core PUBLIC Threads::Threads)
target_compile_options(pnou_core PRIVATE -Wall -Wextra -Wno-unused-parameter)

add_executable(psp-nou-host src/main.cpp)
target_link_libraries(psp-nou-host PRIVATE pnou_core)

# The host side of the dev agent (component D, DOC-66).
add_executable(pnou-agentd src/agentd_main.cpp src/agent_server.cpp src/agent_commands.cpp src/agent_channels.cpp)
target_link_libraries(pnou-agentd PRIVATE pnou_core)
target_compile_options(pnou-agentd PRIVATE -Wall -Wextra -Wno-unused-parameter)

# The USB link (C1) needs libusb-1.0. Without it, the host builds with the TCP links only.
find_package(PkgConfig)
if(PkgConfig_FOUND)
  pkg_check_modules(LIBUSB IMPORTED_TARGET libusb-1.0)
endif()
if(LIBUSB_FOUND)
  target_sources(pnou_core PRIVATE src/link_usb.cpp)
  target_compile_definitions(pnou_core PUBLIC PNOU_HAVE_LIBUSB)
  target_link_libraries(pnou_core PUBLIC PkgConfig::LIBUSB)
  message(STATUS "psp-nou-host: USB link with libusb ${LIBUSB_VERSION}")
else()
  message(STATUS "psp-nou-host: no libusb-1.0. The USB link is not built.")
endif()

enable_testing()
add_executable(pnou_unit_tests tests/unit_tests.cpp)
target_link_libraries(pnou_unit_tests PRIVATE pnou_core)
add_test(NAME unit COMMAND pnou_unit_tests)

# Host simulation of the PSP modules (tests/sim).
option(PNOU_BUILD_SIM "Build the host simulation of the PSP modules" ON)
if(PNOU_BUILD_SIM)
  add_subdirectory(../tests/sim sim)
endif()
