# Host simulation of the PSP modules (DOC-60 level L2s): B-k, B-u and the L3 test modules compiled
# for the host against tests/sim/include, linked to psp-nou-host over TCP.
set(PSP ${CMAKE_CURRENT_SOURCE_DIR}/../../psp)
set(PROTO ${CMAKE_CURRENT_SOURCE_DIR}/../../proto)

add_library(psp_sim OBJECT
  psp_sim.c
  sim_backend.c
  ${PSP}/link/main.c
  ${PSP}/link/backend_native.c
  ${PSP}/usbnet/core.c
  ${PSP}/usbnet/inet.c
  ${PSP}/usbnet/net.c
  ${PSP}/usbnet/apctl.c
  ${PSP}/usbnet/resolver.c
  ${PSP}/usbnet/mini.c
  ${PSP}/usbnet/gen_unimpl.c
  ${PSP}/tests/common/pnoutest.c)
target_include_directories(psp_sim PUBLIC include ${PSP}/include ${PROTO} ${PSP}/link ${PSP}/usbnet ${PSP}/tests/common)
target_compile_definitions(psp_sim PUBLIC PNOU_SIM)
target_compile_options(psp_sim PRIVATE -Wall -Wno-unused-function -Wno-format -fno-builtin-printf)
set_source_files_properties(${PSP}/link/main.c PROPERTIES COMPILE_DEFINITIONS "module_start=link_module_start;module_stop=link_module_stop")
set_source_files_properties(${PSP}/usbnet/core.c PROPERTIES COMPILE_DEFINITIONS "module_start=usbnet_module_start;module_stop=usbnet_module_stop")

file(GLOB CAP_DIRS LIST_DIRECTORIES true ${PSP}/tests/cap_*)
foreach(dir ${CAP_DIRS})
  get_filename_component(cap ${dir} NAME)
  add_executable(${cap}_sim ${dir}/main.c $<TARGET_OBJECTS:psp_sim>)
  target_include_directories(${cap}_sim PRIVATE include ${PSP}/include ${PROTO} ${PSP}/tests/common)
  target_compile_definitions(${cap}_sim PRIVATE PNOU_SIM)
  target_link_libraries(${cap}_sim PRIVATE Threads::Threads)
endforeach()
