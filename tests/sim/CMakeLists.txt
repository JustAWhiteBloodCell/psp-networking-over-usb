# Host simulation of the PSP modules (DOC-60 level L2s): B-k, B-u and the L3 test modules compiled
# for the host against tests/sim/include, linked to psp-nou-host over TCP.
set(PSP ${CMAKE_CURRENT_SOURCE_DIR}/../../psp)
set(PROTO ${CMAKE_CURRENT_SOURCE_DIR}/../../proto)

add_library(psp_sim OBJECT
  psp_sim.c
  sim_backend.c
  ${PSP}/link/backend_native.c
  ${PSP}/link/backend_agent.c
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

# B-k main and CTL. Variants test the CTL defines (WIRE-90): full, exit-vsh only, none.
function(pnou_sim_link name)
  add_library(${name} OBJECT ${PSP}/link/main.c ${PSP}/link/ctl.c)
  target_include_directories(${name} PUBLIC include ${PSP}/include ${PROTO} ${PSP}/link)
  target_compile_definitions(${name} PUBLIC PNOU_SIM ${ARGN})
  target_compile_options(${name} PRIVATE -Wall -Wno-unused-function -Wno-format -fno-builtin-printf)
endfunction()
pnou_sim_link(psp_sim_link)
pnou_sim_link(psp_sim_link_exitonly PNOU_ENABLE_CTL_LOADEXEC=0 PNOU_ENABLE_CTL_COLD_RESET=0)
pnou_sim_link(psp_sim_link_noctl PNOU_ENABLE_CTL=0)

set_source_files_properties(${PSP}/link/main.c PROPERTIES COMPILE_DEFINITIONS "module_start=link_module_start;module_stop=link_module_stop")
set_source_files_properties(${PSP}/usbnet/core.c PROPERTIES COMPILE_DEFINITIONS "module_start=usbnet_module_start;module_stop=usbnet_module_stop")

file(GLOB CAP_DIRS LIST_DIRECTORIES true ${PSP}/tests/cap_*)
foreach(dir ${CAP_DIRS})
  get_filename_component(cap ${dir} NAME)
  add_executable(${cap}_sim ${dir}/main.c $<TARGET_OBJECTS:psp_sim> $<TARGET_OBJECTS:psp_sim_link>)
  target_include_directories(${cap}_sim PRIVATE include ${PSP}/include ${PROTO} ${PSP}/tests/common)
  target_compile_definitions(${cap}_sim PRIVATE PNOU_SIM)
  target_link_libraries(${cap}_sim PRIVATE Threads::Threads)
endforeach()

foreach(v "" _exitonly _noctl)
  add_executable(idle${v}_sim idle_main.c $<TARGET_OBJECTS:psp_sim> $<TARGET_OBJECTS:psp_sim_link${v}>)
  target_link_libraries(idle${v}_sim PRIVATE Threads::Threads)
endforeach()

# The own hook of A (psp/shim/hook.c): pure instruction code, tested on the host (DEC-25).
add_executable(shim_hook_tests hook_tests.c ${PSP}/shim/hook.c)
target_include_directories(shim_hook_tests PRIVATE ${PSP}/shim)
add_test(NAME shim_hook COMMAND shim_hook_tests)

# The dev agent (G, DOC-66) against pnou-agentd. psp_sim.c without B-k and B-u (PNOU_SIM_AGENT).
add_executable(agent_io_sim agent_io_main.c psp_sim.c sim_agent_link.c sim_modules.c
  ${PSP}/agent/main.c ${PSP}/agent/io.c ${PSP}/agent/cmd.c ${PSP}/agent/chan.c ${PSP}/link/ctl.c)
target_include_directories(agent_io_sim PRIVATE include ${PSP}/include ${PROTO} ${PSP}/link ${PSP}/agent)
target_compile_definitions(agent_io_sim PRIVATE PNOU_SIM PNOU_SIM_AGENT AGENT_LINK=pnou_agent_sim_link)
target_compile_options(agent_io_sim PRIVATE -Wall -Wno-unused-function -Wno-format-truncation)
set_source_files_properties(${PSP}/agent/main.c TARGET_DIRECTORY agent_io_sim PROPERTIES COMPILE_DEFINITIONS "module_start=agent_module_start;module_stop=agent_module_stop")
target_link_libraries(agent_io_sim PRIVATE Threads::Threads)

# DEV-51: B-k over channel 5 of the dev agent, all in one process (agent, B-k, B-u, test module),
# against pnou-agentd and psp-nou-host. tests/wire/test_agent_sim.py (AgentStack) runs them.
add_library(psp_sim_via_agent OBJECT
  psp_sim.c sim_backend.c sim_agent_link.c sim_modules.c
  ${PSP}/link/backend_native.c ${PSP}/link/backend_agent.c
  ${PSP}/usbnet/core.c ${PSP}/usbnet/inet.c ${PSP}/usbnet/net.c ${PSP}/usbnet/apctl.c
  ${PSP}/usbnet/resolver.c ${PSP}/usbnet/mini.c ${PSP}/usbnet/gen_unimpl.c
  ${PSP}/tests/common/pnoutest.c
  ${PSP}/agent/main.c ${PSP}/agent/io.c ${PSP}/agent/cmd.c ${PSP}/agent/chan.c)
target_include_directories(psp_sim_via_agent PUBLIC include ${PSP}/include ${PROTO} ${PSP}/link ${PSP}/usbnet ${PSP}/tests/common ${PSP}/agent)
target_compile_definitions(psp_sim_via_agent PUBLIC PNOU_SIM PRIVATE PNOU_SIM_VIA_AGENT AGENT_LINK=pnou_agent_sim_link)
target_compile_options(psp_sim_via_agent PRIVATE -Wall -Wno-unused-function -Wno-format -Wno-format-truncation -fno-builtin-printf)
foreach(dir ${CAP_DIRS})
  get_filename_component(cap ${dir} NAME)
  add_executable(${cap}_agent_sim ${dir}/main.c $<TARGET_OBJECTS:psp_sim_via_agent> $<TARGET_OBJECTS:psp_sim_link>)
  target_include_directories(${cap}_agent_sim PRIVATE include ${PSP}/include ${PROTO} ${PSP}/tests/common)
  target_compile_definitions(${cap}_agent_sim PRIVATE PNOU_SIM)
  target_link_libraries(${cap}_agent_sim PRIVATE Threads::Threads)
endforeach()
