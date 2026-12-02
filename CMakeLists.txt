cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "Please define VITASDK to point to your SDK path!")
  endif()
endif()

project(RegistryEditor C CXX ASM)
include("${VITASDK}/share/vita.cmake" REQUIRED)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(NOT EXISTS "$ENV{VITASDK}/arm-vita-eabi/include/paf.h")
  message(FATAL_ERROR "PAF headers not found in $ENV{VITASDK}/arm-vita-eabi/include/paf.h. Install vitasdk-paf-component first.")
endif()

find_program(PSP2CXML_TOOL NAMES psp2cxml-tool
  HINTS
    "$ENV{VITASDK}/bin"
    "/usr/local/bin"
)
if(NOT PSP2CXML_TOOL)
  message(FATAL_ERROR "psp2cxml-tool not found. Install it in PATH or pass -DPSP2CXML_TOOL=/path/to/psp2cxml-tool.")
endif()

set(VITA_APP_NAME "RegistryEditor")
set(VITA_TITLEID "REGEDIT01")
set(VITA_VERSION "02.00")

# Show transparent system infobar and disable extended game memory for sysapp mode
set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE=33408 -d ATTRIBUTE2=0")

set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wl,-q -Wall -O2 -fno-inline -fno-builtin -fshort-wchar")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fno-rtti -fno-exceptions -Wl,-q -Wall -O2 -fno-builtin -fshort-wchar -Wno-unused-function -Wno-sign-compare -include limits")

# Build PAF RCO resource into the build directory
set(RCO_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/res/registryeditor_plugin.xml")
set(RCO_STAGED_XML "${CMAKE_CURRENT_BINARY_DIR}/res/registryeditor_plugin.xml")
set(RCO_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/res/registryeditor_plugin.rco")

add_custom_command(
  OUTPUT "${RCO_OUTPUT}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/res"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different "${RCO_SOURCE}" "${RCO_STAGED_XML}"
  COMMAND "${PSP2CXML_TOOL}" "${RCO_STAGED_XML}"
  DEPENDS "${RCO_SOURCE}"
  COMMENT "Compiling PAF RCO resource"
  VERBATIM
)
add_custom_target(registryeditor_rco ALL DEPENDS "${RCO_OUTPUT}")

add_executable(${PROJECT_NAME}
  main.cpp
  regs.c
)

set_target_properties(${PROJECT_NAME} PROPERTIES
  LINK_FLAGS "-nostartfiles -nostdlib"
  COMPILE_FLAGS "'-D__declspec(__v__)=/**/'"
)

target_link_libraries(${PROJECT_NAME}
  SceAppMgr_stub
  SceKernelThreadMgr_stub
  SceSysmodule_stub
  SceLibKernel_stub
  SceIofilemgr_stub
  SceProcessmgr_stub
  SceRegistryMgr_stub
  ScePaf_stub_weak
)

vita_create_self(eboot.bin ${PROJECT_NAME}
  CONFIG exports.yml
  UNSAFE
  STRIPPED
  REL_OPTIMIZE
  MEMSIZE 0x8000
  ATTRIBUTE 0x0
)

vita_create_vpk(${PROJECT_NAME}.vpk ${VITA_TITLEID} eboot.bin
  VERSION ${VITA_VERSION}
  NAME ${VITA_APP_NAME}
  FILE sce_sys/icon0.png sce_sys/icon0.png
  FILE sce_sys/pic0.png sce_sys/pic0.png
  FILE sce_sys/livearea/contents/bg0.png sce_sys/livearea/contents/bg0.png
  FILE sce_sys/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE sce_sys/livearea/contents/frame1.png sce_sys/livearea/contents/frame1.png
  FILE sce_sys/livearea/contents/frame2.png sce_sys/livearea/contents/frame2.png
  FILE sce_sys/livearea/contents/frame3.png sce_sys/livearea/contents/frame3.png
  FILE sce_sys/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
  FILE "${RCO_OUTPUT}" registryeditor_plugin.rco
)

add_dependencies(${PROJECT_NAME}.vpk-vpk registryeditor_rco)
