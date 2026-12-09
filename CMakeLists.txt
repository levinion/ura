cmake_minimum_required(VERSION 3.25)

project(ura VERSION 0.3.3 LANGUAGES C CXX)

include(FetchContent)

# Match the Meson installation layout: binaries and data under /usr, system
# configuration under /etc even when the install prefix is /usr.
if(NOT DEFINED CMAKE_INSTALL_SYSCONFDIR)
  set(CMAKE_INSTALL_SYSCONFDIR "/etc" CACHE PATH "System configuration directory")
endif()
include(GNUInstallDirs)

if(CMAKE_INSTALL_SYSCONFDIR STREQUAL "etc")
  set(CMAKE_INSTALL_SYSCONFDIR "/etc" CACHE PATH "System configuration directory" FORCE)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  set(CMAKE_INSTALL_PREFIX "/usr" CACHE PATH "Install prefix" FORCE)
endif()

option(URA_BUILD_TESTS "Build Ura unit tests" ON)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(Vulkan REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

find_program(SLANGC_EXECUTABLE
  NAMES slangc
  HINTS /opt/shader-slang-bin/bin /usr/local/bin
  REQUIRED
)
find_program(WAYLAND_SCANNER_EXECUTABLE NAMES wayland-scanner REQUIRED)

pkg_check_modules(WLROOTS REQUIRED IMPORTED_TARGET wlroots-0.20)
pkg_check_modules(WAYLAND_SERVER REQUIRED IMPORTED_TARGET wayland-server)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(LUAJIT REQUIRED IMPORTED_TARGET luajit)
pkg_check_modules(LIBNOTIFY REQUIRED IMPORTED_TARGET libnotify)
pkg_check_modules(LIBINPUT REQUIRED IMPORTED_TARGET libinput)
pkg_check_modules(CXXOPTS REQUIRED IMPORTED_TARGET cxxopts)
pkg_check_modules(GBM REQUIRED IMPORTED_TARGET gbm)
pkg_check_modules(LIBDRM REQUIRED IMPORTED_TARGET libdrm)
pkg_check_modules(PIXMAN REQUIRED IMPORTED_TARGET pixman-1)
pkg_check_modules(GDK_PIXBUF REQUIRED IMPORTED_TARGET gdk-pixbuf-2.0)
pkg_check_modules(SHADERC REQUIRED IMPORTED_TARGET shaderc)

find_package(entt CONFIG QUIET)
find_path(ENTT_INCLUDE_DIR entt/entt.hpp REQUIRED)
if(TARGET EnTT::EnTT)
  set(URA_ENTT_TARGET EnTT::EnTT)
else()
  add_library(ura_entt INTERFACE)
  target_include_directories(ura_entt SYSTEM INTERFACE ${ENTT_INCLUDE_DIR})
  set(URA_ENTT_TARGET ura_entt)
endif()

find_package(glaze CONFIG QUIET)
find_path(GLAZE_INCLUDE_DIR glaze/glaze.hpp REQUIRED)
if(TARGET glaze::glaze)
  set(URA_GLAZE_TARGET glaze::glaze)
else()
  add_library(ura_glaze INTERFACE)
  target_include_directories(ura_glaze SYSTEM INTERFACE ${GLAZE_INCLUDE_DIR})
  set(URA_GLAZE_TARGET ura_glaze)
endif()

find_package(sol2 CONFIG QUIET)
if(TARGET sol2::sol2)
  set(URA_SOL2_TARGET sol2::sol2)
else()
  pkg_check_modules(SOL2 QUIET IMPORTED_TARGET sol2)
  if(TARGET PkgConfig::SOL2)
    set(URA_SOL2_TARGET PkgConfig::SOL2)
  else()
    set(SOL2_TESTS OFF CACHE BOOL "" FORCE)
    set(SOL2_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SOL2_INTEROP_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SOL2_DOCS OFF CACHE BOOL "" FORCE)
    set(SOL2_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
      sol2
      GIT_REPOSITORY https://github.com/ThePhD/sol2.git
      GIT_TAG c1f95a773c6f8f4fde8ca3efe872e7286afe4444
      GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(sol2)
    set(URA_SOL2_TARGET sol2::sol2)
  endif()
endif()

pkg_check_modules(HIERRO_NATIVE QUIET IMPORTED_TARGET hierro-native)
if(HIERRO_NATIVE_FOUND)
  set(URA_HIERRO_TARGETS PkgConfig::HIERRO_NATIVE)
else()
  find_package(hierro CONFIG QUIET)
  if(TARGET hierro_vulkan_native AND TARGET hierro)
    set(URA_HIERRO_TARGETS hierro_vulkan_native hierro)
  else()
    set(HIERRO_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(HIERRO_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(HIERRO_BUILD_SCENE OFF CACHE BOOL "" FORCE)
    set(HIERRO_BUILD_DEBUG_UI OFF CACHE BOOL "" FORCE)
    set(HIERRO_BUILD_AUDIO OFF CACHE BOOL "" FORCE)
    set(HIERRO_BUILD_PHYSICS2D OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
      hierro
      GIT_REPOSITORY https://github.com/levinion/hierro.git
      GIT_TAG main
      GIT_SHALLOW TRUE
    )
    FetchContent_GetProperties(hierro)
    if(NOT hierro_POPULATED)
      if(POLICY CMP0169)
        cmake_policy(PUSH)
        cmake_policy(SET CMP0169 OLD)
      endif()
      FetchContent_Populate(hierro)
      if(POLICY CMP0169)
        cmake_policy(POP)
      endif()
    endif()
    # EXCLUDE_FROM_ALL keeps hierro's own install rules out of ura's install
    # tree while still building the linked targets as dependencies.
    add_subdirectory(${hierro_SOURCE_DIR} ${hierro_BINARY_DIR} EXCLUDE_FROM_ALL)
    set(URA_HIERRO_TARGETS hierro_vulkan_native hierro)
  endif()
endif()

set(URA_LINK_LIBRARIES
  PkgConfig::WLROOTS
  PkgConfig::WAYLAND_SERVER
  PkgConfig::XKBCOMMON
  PkgConfig::LUAJIT
  PkgConfig::LIBNOTIFY
  PkgConfig::LIBINPUT
  PkgConfig::CXXOPTS
  PkgConfig::GBM
  PkgConfig::LIBDRM
  PkgConfig::PIXMAN
  PkgConfig::GDK_PIXBUF
  PkgConfig::SHADERC
  ${URA_HIERRO_TARGETS}
  Vulkan::Vulkan
  Threads::Threads
  ${URA_ENTT_TARGET}
  ${URA_GLAZE_TARGET}
  ${URA_SOL2_TARGET}
)

function(ura_apply_common_options target)
  target_include_directories(${target} PRIVATE
    ${PROJECT_SOURCE_DIR}/src
    ${PROJECT_BINARY_DIR}
    ${PROJECT_SOURCE_DIR}
  )
  target_compile_definitions(${target} PRIVATE
    "URA_PROJECT_VERSION=\"${PROJECT_VERSION}\""
    "URA_RUNTIME_LUA_DIR=\"${PROJECT_SOURCE_DIR}/ura/runtime/lua\""
    "WLR_USE_UNSTABLE"
    "CXXOPTS_NO_EXCEPTIONS"
    "VULKAN_HPP_NO_EXCEPTIONS"
  )
  target_compile_options(${target} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-Wall>
    $<$<COMPILE_LANGUAGE:CXX>:-Wextra>
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-unused-parameter>
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-array-bounds>
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-keyword-macro>
  )
  set_target_properties(${target} PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
  )
  target_link_libraries(${target} PRIVATE ${URA_LINK_LIBRARIES})
endfunction()

set(URA_SHADER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/render/hierro/shaders)
set(URA_SHADER_HEADER ${CMAKE_CURRENT_BINARY_DIR}/ura_quad_shaders.hpp)
set(URA_SHADER_SPV ${CMAKE_CURRENT_BINARY_DIR}/ura_quad.spv)
set(URA_SHADER_BINDLESS_SPV ${CMAKE_CURRENT_BINARY_DIR}/ura_quad.bindless.spv)

add_custom_command(
  OUTPUT ${URA_SHADER_SPV} ${URA_SHADER_BINDLESS_SPV}
  COMMAND ${Python3_EXECUTABLE}
    ${URA_SHADER_DIR}/embed_spirv.py compile
    ${SLANGC_EXECUTABLE}
    ${URA_SHADER_DIR}/ura_quad.slang
    ${CMAKE_CURRENT_BINARY_DIR}
  DEPENDS
    ${URA_SHADER_DIR}/ura_quad.slang
    ${URA_SHADER_DIR}/hierro_bindless.slang
    ${URA_SHADER_DIR}/embed_spirv.py
  VERBATIM
)
add_custom_command(
  OUTPUT ${URA_SHADER_HEADER}
  COMMAND ${Python3_EXECUTABLE}
    ${URA_SHADER_DIR}/embed_spirv.py embed
    ${CMAKE_CURRENT_BINARY_DIR}
  DEPENDS ${URA_SHADER_SPV} ${URA_SHADER_BINDLESS_SPV}
  VERBATIM
)

file(GLOB PROTOCOL_XML CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/protocols/*.xml)
set(URA_PROTOCOL_HEADERS)
foreach(xml ${PROTOCOL_XML})
  get_filename_component(protocol_name ${xml} NAME_WE)
  set(protocol_header ${CMAKE_CURRENT_BINARY_DIR}/${protocol_name}-protocol.h)
  add_custom_command(
    OUTPUT ${protocol_header}
    COMMAND ${WAYLAND_SCANNER_EXECUTABLE} server-header ${xml} ${protocol_header}
    DEPENDS ${xml}
    VERBATIM
  )
  list(APPEND URA_PROTOCOL_HEADERS ${protocol_header})
endforeach()

set(URA_IPC_SOURCE ${CMAKE_CURRENT_BINARY_DIR}/ipc.c)
add_custom_command(
  OUTPUT ${URA_IPC_SOURCE}
  COMMAND ${WAYLAND_SCANNER_EXECUTABLE} private-code
    ${CMAKE_CURRENT_SOURCE_DIR}/protocols/ura-ipc.xml
    ${URA_IPC_SOURCE}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/protocols/ura-ipc.xml
  VERBATIM
)

file(GLOB_RECURSE URA_APP_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
)
list(FILTER URA_APP_SOURCES EXCLUDE REGEX "/src/render/hierro/")
file(GLOB_RECURSE URA_HIERRO_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/src/render/hierro/*.cpp
)

set(URA_PLUGIN_SOURCES ${URA_APP_SOURCES})
list(REMOVE_ITEM URA_PLUGIN_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)

set(URA_GENERATED_SOURCES
  ${URA_PROTOCOL_HEADERS}
  ${URA_IPC_SOURCE}
  ${URA_SHADER_HEADER}
)
add_custom_target(ura-generated-headers DEPENDS ${URA_GENERATED_SOURCES})

add_executable(ura
  ${URA_APP_SOURCES}
  ${URA_HIERRO_SOURCES}
  ${URA_GENERATED_SOURCES}
)
ura_apply_common_options(ura)
add_dependencies(ura ura-generated-headers)

install(TARGETS ura RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/ura
  DESTINATION ${CMAKE_INSTALL_DATADIR}
)
install(FILES assets/init.lua
  DESTINATION ${CMAKE_INSTALL_SYSCONFDIR}/ura
)
install(FILES assets/ura.desktop
  DESTINATION ${CMAKE_INSTALL_DATADIR}/wayland-sessions
)
install(FILES
  assets/completions/zsh/_ura
  assets/completions/zsh/_ura-shell
  assets/completions/zsh/_ura-plugin
  assets/completions/zsh/_ura-cmd
  DESTINATION ${CMAKE_INSTALL_DATADIR}/zsh/site-functions
)
install(FILES
  tools/scripts/ura-cmd
  tools/scripts/ura-plugin
  tools/scripts/ura-repl
  DESTINATION ${CMAKE_INSTALL_BINDIR}
  PERMISSIONS
    OWNER_READ OWNER_WRITE OWNER_EXECUTE
    GROUP_READ GROUP_EXECUTE
    WORLD_READ WORLD_EXECUTE
)

find_program(CARGO_EXECUTABLE NAMES cargo)
if(CARGO_EXECUTABLE)
  set(URA_SHELL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tools/ura-shell)
  set(URA_SHELL_BIN ${CMAKE_CURRENT_BINARY_DIR}/ura-shell-bin)
  add_custom_command(
    OUTPUT ${URA_SHELL_BIN}
    COMMAND ${CARGO_EXECUTABLE} build --release --locked
      --manifest-path ${URA_SHELL_DIR}/Cargo.toml
    COMMAND ${CMAKE_COMMAND} -E copy
      ${URA_SHELL_DIR}/target/release/ura-shell
      ${URA_SHELL_BIN}
    DEPENDS
      ${URA_SHELL_DIR}/Cargo.toml
      ${URA_SHELL_DIR}/Cargo.lock
      ${URA_SHELL_DIR}/src/main.rs
    VERBATIM
  )
  add_custom_target(ura-shell ALL DEPENDS ${URA_SHELL_BIN})
  install(PROGRAMS ${URA_SHELL_BIN} DESTINATION ${CMAKE_INSTALL_BINDIR} RENAME ura-shell)
endif()

if(URA_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
