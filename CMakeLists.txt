cmake_minimum_required(VERSION 3.25)

project(ura VERSION 0.3.3 LANGUAGES C CXX)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/CPM.cmake)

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

option(URA_COMPILE_SHADERS "Recompile Slang shaders with slangc" OFF)
if(URA_COMPILE_SHADERS)
  find_program(SLANGC_EXECUTABLE
    NAMES slangc
    HINTS /opt/shader-slang-bin/bin /usr/local/bin
    REQUIRED
  )
endif()
find_program(WAYLAND_SCANNER_EXECUTABLE NAMES wayland-scanner REQUIRED)

pkg_check_modules(WLROOTS REQUIRED IMPORTED_TARGET wlroots-0.20)
pkg_check_modules(WAYLAND_SERVER REQUIRED IMPORTED_TARGET wayland-server)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(LIBINPUT REQUIRED IMPORTED_TARGET libinput)
pkg_check_modules(GBM REQUIRED IMPORTED_TARGET gbm)
pkg_check_modules(LIBDRM REQUIRED IMPORTED_TARGET libdrm)
pkg_check_modules(PIXMAN REQUIRED IMPORTED_TARGET pixman-1)

find_package(glaze CONFIG QUIET)
find_path(GLAZE_INCLUDE_DIR glaze/glaze.hpp REQUIRED)
if(TARGET glaze::glaze)
  set(URA_GLAZE_TARGET glaze::glaze)
else()
  add_library(ura_glaze INTERFACE)
  target_include_directories(ura_glaze SYSTEM INTERFACE ${GLAZE_INCLUDE_DIR})
  set(URA_GLAZE_TARGET ura_glaze)
endif()

CPMAddPackage(
  NAME quickjs
  GITHUB_REPOSITORY quickjs-ng/quickjs
  GIT_TAG v0.18.0
  GIT_SHALLOW TRUE
  EXCLUDE_FROM_ALL YES
  OPTIONS
    "QJS_BUILD_EXAMPLES OFF"
    "QJS_BUILD_CLI_STATIC OFF"
    "QJS_ENABLE_INSTALL OFF"
    "QJS_BUILD_LIBC OFF"
)

CPMAddPackage(
  NAME lyra
  GITHUB_REPOSITORY bfgroup/Lyra
  GIT_TAG 1.8.0
  GIT_SHALLOW TRUE
  DOWNLOAD_ONLY YES
)

pkg_check_modules(HIERRO_NATIVE QUIET IMPORTED_TARGET hierro-native)
if(HIERRO_NATIVE_FOUND)
  set(URA_HIERRO_TARGETS PkgConfig::HIERRO_NATIVE)
else()
  CPMFindPackage(
    NAME hierro
    GITHUB_REPOSITORY levinion/hierro
    GIT_TAG bc58f40c8f09a3c10e6eb6781746a1a6fe1f9152
    GIT_SHALLOW TRUE
    EXCLUDE_FROM_ALL YES
    OPTIONS
      "HIERRO_BUILD_TESTS OFF"
      "HIERRO_BUILD_EXAMPLES OFF"
      "HIERRO_BUILD_SCENE OFF"
      "HIERRO_BUILD_WINDOW OFF"
      "HIERRO_BUILD_UI OFF"
      "HIERRO_BUILD_SCENE2D OFF"
      "HIERRO_BUILD_DEBUG_UI OFF"
      "HIERRO_BUILD_AUDIO OFF"
      "HIERRO_BUILD_PHYSICS2D OFF"
  )
  set(URA_HIERRO_TARGETS hierro_vulkan_native hierro)
endif()

set(URA_LINK_LIBRARIES
  PkgConfig::WLROOTS
  PkgConfig::WAYLAND_SERVER
  PkgConfig::XKBCOMMON
  PkgConfig::LIBINPUT
  PkgConfig::GBM
  PkgConfig::LIBDRM
  PkgConfig::PIXMAN
  ${URA_HIERRO_TARGETS}
  Vulkan::Vulkan
  Threads::Threads
  ${URA_GLAZE_TARGET}
  qjs
)

function(ura_apply_common_options target)
  target_include_directories(${target} PRIVATE
    ${PROJECT_SOURCE_DIR}/src
    ${PROJECT_BINARY_DIR}
    ${PROJECT_SOURCE_DIR}
    ${lyra_SOURCE_DIR}/include
  )
  target_compile_definitions(${target} PRIVATE
    "URA_PROJECT_VERSION=\"${PROJECT_VERSION}\""
    "WLR_USE_UNSTABLE"
    "HIERRO_NO_SHORT_MACROS"
    "URA_QUAD_SPV_FILE=\"${PROJECT_SOURCE_DIR}/src/render/bridge/shaders/ura_quad.spv\""
    "URA_QUAD_BINDLESS_SPV_FILE=\"${PROJECT_SOURCE_DIR}/src/render/bridge/shaders/ura_quad.bindless.spv\""
    "URA_RUNTIME_JS_FILE=\"${PROJECT_SOURCE_DIR}/src/script/runtime.js\""
    "URA_LAYOUT_JS_FILE=\"${PROJECT_SOURCE_DIR}/src/script/layout.js\""
    "URA_ANIMATION_JS_FILE=\"${PROJECT_SOURCE_DIR}/src/script/animation.js\""
    "URA_URA_DTS_FILE=\"${PROJECT_SOURCE_DIR}/src/script/ura.d.ts\""
    "URA_ZSH_COMPLETION_FILE=\"${PROJECT_SOURCE_DIR}/src/cli/completions/ura.zsh\""
    "URA_BASH_COMPLETION_FILE=\"${PROJECT_SOURCE_DIR}/src/cli/completions/ura.bash\""
    "URA_FISH_COMPLETION_FILE=\"${PROJECT_SOURCE_DIR}/src/cli/completions/ura.fish\""
    "URA_INIT_JS_FILE=\"${PROJECT_SOURCE_DIR}/assets/init.js\""
    "URA_LOGO_ALPHA_FILE=\"${PROJECT_SOURCE_DIR}/assets/logo.alpha\""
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

# #embed dependencies: Ninja does not track embedded files by itself, and a
# stale object would silently ship an old runtime.js / ura.d.ts / init.js.
set_source_files_properties(
  ${PROJECT_SOURCE_DIR}/src/script/engine.cpp
  ${PROJECT_SOURCE_DIR}/src/script/engine_modules.cpp
  ${PROJECT_SOURCE_DIR}/src/cli/cli.cpp
  ${PROJECT_SOURCE_DIR}/src/cli/config_sync.cpp
  ${PROJECT_SOURCE_DIR}/tests/script_engine.cpp
  ${PROJECT_SOURCE_DIR}/tests/script_plugins.cpp
  PROPERTIES OBJECT_DEPENDS
    "${PROJECT_SOURCE_DIR}/src/script/runtime.js;${PROJECT_SOURCE_DIR}/src/script/layout.js;${PROJECT_SOURCE_DIR}/src/script/animation.js;${PROJECT_SOURCE_DIR}/src/script/ura.d.ts;${PROJECT_SOURCE_DIR}/assets/init.js"
)
set_source_files_properties(
  ${PROJECT_SOURCE_DIR}/src/cli/cli.cpp
  PROPERTIES OBJECT_DEPENDS
    "${PROJECT_SOURCE_DIR}/src/cli/completions/ura.zsh;${PROJECT_SOURCE_DIR}/src/cli/completions/ura.bash;${PROJECT_SOURCE_DIR}/src/cli/completions/ura.fish"
)
set_source_files_properties(
  ${PROJECT_SOURCE_DIR}/src/render/compositor.cpp
  PROPERTIES OBJECT_DEPENDS "${PROJECT_SOURCE_DIR}/assets/logo.alpha"
)

set(URA_SHADER_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src/render/bridge/shaders)
set(URA_SHADER_SPV ${URA_SHADER_DIR}/ura_quad.spv)
set(URA_SHADER_BINDLESS_SPV ${URA_SHADER_DIR}/ura_quad.bindless.spv)

if(URA_COMPILE_SHADERS)
add_custom_command(
  OUTPUT ${URA_SHADER_SPV}
  COMMAND ${SLANGC_EXECUTABLE}
    ${URA_SHADER_DIR}/ura_quad.slang
    -target spirv -g
    -warnings-disable 41012
    -warnings-disable 39001
    -emit-spirv-directly
    -fvk-use-entrypoint-name
    -entry vertMain
    -entry fragMain
    -profile spirv_1_6
    -capability spvDescriptorHeapEXT
    -capability SPV_KHR_untyped_pointers
    -capability SPV_KHR_physical_storage_buffer
    -o ${URA_SHADER_SPV}
  DEPENDS
    ${URA_SHADER_DIR}/ura_quad.slang
    ${URA_SHADER_DIR}/hierro_bindless.slang
  VERBATIM
)
add_custom_command(
  OUTPUT ${URA_SHADER_BINDLESS_SPV}
  COMMAND ${SLANGC_EXECUTABLE}
    ${URA_SHADER_DIR}/ura_quad.slang
    -target spirv -g
    -warnings-disable 41012
    -warnings-disable 39001
    -emit-spirv-directly
    -fvk-use-entrypoint-name
    -entry vertMain
    -entry fragMain
    -profile spirv_1_5
    -DHIERRO_BINDLESS_SET=1
    -capability SPV_KHR_physical_storage_buffer
    -o ${URA_SHADER_BINDLESS_SPV}
  DEPENDS
    ${URA_SHADER_DIR}/ura_quad.slang
    ${URA_SHADER_DIR}/hierro_bindless.slang
  VERBATIM
)
endif()

pkg_check_modules(WAYLAND_PROTOCOLS REQUIRED wayland-protocols)
pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)
pkg_check_modules(WLR_PROTOCOLS QUIET wlr-protocols)
if(WLR_PROTOCOLS_FOUND)
  pkg_get_variable(WLR_PROTOCOLS_DIR wlr-protocols pkgdatadir)
else()
  CPMAddPackage(
    NAME wlr-protocols
    GIT_REPOSITORY https://gitlab.freedesktop.org/wlroots/wlr-protocols.git
    GIT_TAG master
    DOWNLOAD_ONLY YES
  )
  set(WLR_PROTOCOLS_DIR ${wlr-protocols_SOURCE_DIR})
endif()

set(URA_PROTOCOL_XML
  ${WAYLAND_PROTOCOLS_DIR}/stable/xdg-shell/xdg-shell.xml
  ${WAYLAND_PROTOCOLS_DIR}/stable/tablet/tablet-v2.xml
  ${WAYLAND_PROTOCOLS_DIR}/staging/cursor-shape/cursor-shape-v1.xml
  ${WAYLAND_PROTOCOLS_DIR}/staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml
  ${WAYLAND_PROTOCOLS_DIR}/unstable/pointer-constraints/pointer-constraints-unstable-v1.xml
  ${WLR_PROTOCOLS_DIR}/unstable/wlr-layer-shell-unstable-v1.xml
  ${WLR_PROTOCOLS_DIR}/unstable/wlr-output-power-management-unstable-v1.xml
)
set(URA_PROTOCOL_HEADERS)
foreach(xml ${URA_PROTOCOL_XML})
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

file(GLOB_RECURSE URA_APP_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp
)
file(GLOB_RECURSE URA_RENDER_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/src/render/*.cpp
)
list(FILTER URA_RENDER_SOURCES EXCLUDE REGEX
  "/src/render/plugin\\.cpp$")

set(URA_PLUGIN_SOURCES ${URA_APP_SOURCES})
list(REMOVE_ITEM URA_PLUGIN_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp)

set(URA_GENERATED_SOURCES
  ${URA_PROTOCOL_HEADERS}
)
add_custom_target(ura-generated-headers DEPENDS
  ${URA_GENERATED_SOURCES}
  ${URA_SHADER_SPV}
  ${URA_SHADER_BINDLESS_SPV}
)

add_executable(ura
  ${URA_APP_SOURCES}
  ${URA_GENERATED_SOURCES}
)
ura_apply_common_options(ura)
add_dependencies(ura ura-generated-headers)

install(TARGETS ura RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES assets/init.js
  DESTINATION ${CMAKE_INSTALL_SYSCONFDIR}/ura
)
install(FILES src/script/ura.d.ts
  DESTINATION ${CMAKE_INSTALL_DATADIR}/ura
)
install(FILES assets/ura.desktop
  DESTINATION ${CMAKE_INSTALL_DATADIR}/wayland-sessions
)

if(URA_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
