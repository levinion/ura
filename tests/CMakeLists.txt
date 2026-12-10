set(URA_TEST_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR})

function(ura_add_test_executable target)
  add_executable(${target} ${ARGN} ${URA_PROTOCOL_HEADERS})
  ura_apply_common_options(${target})
  add_dependencies(${target} ura-generated-headers)
endfunction()

ura_add_test_executable(ura-json-tests
  ${URA_TEST_SOURCE_DIR}/json.cpp
  ${PROJECT_SOURCE_DIR}/src/util/json.cpp
)
add_test(NAME ura-json-primitives COMMAND ura-json-tests primitives)
add_test(NAME ura-json-integer-ranges COMMAND ura-json-tests integer-ranges)
add_test(NAME ura-json-nested-round-trip COMMAND ura-json-tests nested-round-trip)
add_test(NAME ura-json-invalid-input COMMAND ura-json-tests invalid-json)



ura_add_test_executable(ura-script-tests
  ${URA_TEST_SOURCE_DIR}/script.cpp
  ${PROJECT_SOURCE_DIR}/src/script/engine.cpp
)
add_test(NAME ura-script-eval COMMAND ura-script-tests eval)
add_test(NAME ura-script-interrupt COMMAND ura-script-tests interrupt)
add_test(NAME ura-script-snapshot-command COMMAND ura-script-tests snapshot-command)
add_test(NAME ura-script-extension COMMAND ura-script-tests extension)
add_test(NAME ura-script-modules COMMAND ura-script-tests modules)
add_test(NAME ura-script-types COMMAND ura-script-tests types)
set_tests_properties(ura-script-interrupt PROPERTIES TIMEOUT 10)

ura_add_test_executable(ura-ipc-tests
  ${URA_TEST_SOURCE_DIR}/ipc.cpp
  ${PROJECT_SOURCE_DIR}/src/core/ipc.cpp
  ${PROJECT_SOURCE_DIR}/src/core/ipc_client.cpp
)
add_test(NAME ura-ipc-ping-methods COMMAND ura-ipc-tests ping-methods)
add_test(NAME ura-ipc-unknown-method COMMAND ura-ipc-tests unknown-method)
add_test(NAME ura-ipc-malformed-json COMMAND ura-ipc-tests malformed-json)
add_test(NAME ura-ipc-async-reply COMMAND ura-ipc-tests async-reply)
add_test(NAME ura-ipc-events COMMAND ura-ipc-tests events)
add_test(NAME ura-ipc-socket-path COMMAND ura-ipc-tests socket-path)
add_test(NAME ura-ipc-socket-cleanup COMMAND ura-ipc-tests socket-cleanup)

ura_add_test_executable(ura-entity-tests
  ${URA_TEST_SOURCE_DIR}/entity.cpp
  ${PROJECT_SOURCE_DIR}/src/core/entity.cpp
)
add_test(NAME ura-core-entity-identity COMMAND ura-entity-tests identity)
add_test(NAME ura-core-entity-stale-handle COMMAND ura-entity-tests stale-handle)
add_test(NAME ura-core-entity-userdata COMMAND ura-entity-tests userdata)
add_test(NAME ura-core-entity-userdata-bridge COMMAND ura-entity-tests userdata-bridge)
add_test(NAME ura-core-entity-role-components COMMAND ura-entity-tests role-components)

ura_add_test_executable(ura-scene-tests
  ${URA_TEST_SOURCE_DIR}/scene.cpp
  ${PROJECT_SOURCE_DIR}/src/core/entity.cpp
  ${PROJECT_SOURCE_DIR}/src/scene/scene.cpp
  ${PROJECT_SOURCE_DIR}/src/util/tag.cpp
)
add_test(NAME ura-scene-snapshot-order COMMAND ura-scene-tests snapshot-order)
add_test(NAME ura-scene-stale-handle COMMAND ura-scene-tests stale-handle)
add_test(NAME ura-scene-components COMMAND ura-scene-tests components)
add_test(NAME ura-scene-layer-shell COMMAND ura-scene-tests layer-shell)
add_test(NAME ura-scene-snapshot-cache COMMAND ura-scene-tests snapshot-cache)
add_test(NAME ura-scene-session-lock COMMAND ura-scene-tests session-lock)
add_test(NAME ura-scene-rect COMMAND ura-scene-tests rect)
add_test(NAME ura-scene-rotation COMMAND ura-scene-tests rotation)

ura_add_test_executable(ura-animation-tests
  ${URA_TEST_SOURCE_DIR}/animation.cpp
  ${PROJECT_SOURCE_DIR}/src/core/entity.cpp
  ${PROJECT_SOURCE_DIR}/src/scene/scene.cpp
  ${PROJECT_SOURCE_DIR}/src/scene/animation_system.cpp
  ${PROJECT_SOURCE_DIR}/src/util/tag.cpp
)
add_test(NAME ura-animation-easing COMMAND ura-animation-tests easing)
add_test(NAME ura-animation-data-boundary COMMAND ura-animation-tests data-boundary)
add_test(NAME ura-animation-flip COMMAND ura-animation-tests flip)
add_test(NAME ura-animation-retarget COMMAND ura-animation-tests retarget)
add_test(NAME ura-animation-timeout COMMAND ura-animation-tests timeout)
add_test(NAME ura-animation-opacity COMMAND ura-animation-tests opacity)
add_test(NAME ura-animation-opacity-retarget COMMAND ura-animation-tests opacity-retarget)
add_test(NAME ura-animation-transition-move-merge COMMAND ura-animation-tests transition-move-merge)
add_test(NAME ura-animation-destroy-on-finish COMMAND ura-animation-tests destroy-on-finish)
add_test(NAME ura-animation-rotation COMMAND ura-animation-tests rotation)

ura_add_test_executable(ura-frame-planner-tests
  ${URA_TEST_SOURCE_DIR}/frame_planner.cpp
  ${PROJECT_SOURCE_DIR}/src/render/planner.cpp
)
add_test(NAME ura-frame-planner COMMAND ura-frame-planner-tests)

ura_add_test_executable(ura-util-tests
  ${URA_TEST_SOURCE_DIR}/util.cpp
)
add_test(NAME ura-util-strings COMMAND ura-util-tests strings)
add_test(NAME ura-util-rgb COMMAND ura-util-tests rgb)
add_test(NAME ura-util-keybinding COMMAND ura-util-tests keybinding)
add_test(NAME ura-core-status COMMAND ura-util-tests status)
add_test(NAME ura-core-dispatcher-pipe COMMAND ura-util-tests dispatcher-pipe)
add_test(NAME ura-core-dispatcher-timeout COMMAND ura-util-tests dispatcher-timeout)
set_tests_properties(
  ura-core-dispatcher-pipe
  ura-core-dispatcher-timeout
  PROPERTIES TIMEOUT 5
)

ura_add_test_executable(ura-hierro-renderer-tests
  ${URA_TEST_SOURCE_DIR}/hierro_renderer.cpp
  ${PROJECT_SOURCE_DIR}/src/render/compositor.cpp
  ${URA_RENDER_SOURCES}
)
add_test(NAME ura-hierro-renderer COMMAND ura-hierro-renderer-tests)
set_tests_properties(ura-hierro-renderer PROPERTIES TIMEOUT 120)

ura_add_test_executable(ura-frame-renderer-tests
  ${URA_TEST_SOURCE_DIR}/frame_renderer.cpp
  ${PROJECT_SOURCE_DIR}/src/render/compositor.cpp
  ${URA_RENDER_SOURCES}
)
add_test(NAME ura-frame-renderer COMMAND ura-frame-renderer-tests)
set_tests_properties(ura-frame-renderer PROPERTIES TIMEOUT 60)

ura_add_test_executable(ura-plugins-tests
  ${URA_TEST_SOURCE_DIR}/plugins.cpp
  ${URA_PLUGIN_SOURCES}
  ${URA_GENERATED_SOURCES}
)
add_test(NAME ura-plugins COMMAND ura-plugins-tests)
set_tests_properties(ura-plugins PROPERTIES TIMEOUT 120)

find_program(LUAJIT_EXECUTABLE NAMES luajit)
if(LUAJIT_EXECUTABLE)
  add_test(
    NAME ura-animation-lua
    COMMAND ${LUAJIT_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tests/lua/animation.lua
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  )
endif()

find_program(BASH_EXECUTABLE NAMES bash)
if(BASH_EXECUTABLE)
  add_test(NAME ura-cmd-syntax
    COMMAND ${BASH_EXECUTABLE} -n ${PROJECT_SOURCE_DIR}/tools/scripts/ura-cmd)
  add_test(NAME ura-repl-syntax
    COMMAND ${BASH_EXECUTABLE} -n ${PROJECT_SOURCE_DIR}/tools/scripts/ura-repl)
  add_test(NAME ura-cmd-help
    COMMAND ${BASH_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/scripts/ura-cmd help)
  add_test(NAME ura-repl-help
    COMMAND ${BASH_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/scripts/ura-repl --help)
endif()

find_program(PYTHON3_EXECUTABLE NAMES python3)
if(PYTHON3_EXECUTABLE)
  add_test(NAME ura-plugin-help
    COMMAND ${PYTHON3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/scripts/ura-plugin --help)
endif()

find_program(CARGO_EXECUTABLE NAMES cargo)
if(CARGO_EXECUTABLE)
  add_test(
    NAME ura-shell-cli
    COMMAND ${CARGO_EXECUTABLE} test --locked
      --manifest-path ${PROJECT_SOURCE_DIR}/tools/ura-shell/Cargo.toml
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}/tools/ura-shell
  )
endif()
