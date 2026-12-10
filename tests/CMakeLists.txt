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




ura_add_test_executable(ura-cli-tests
  ${URA_TEST_SOURCE_DIR}/cli.cpp
  ${PROJECT_SOURCE_DIR}/src/cli/cli.cpp
  ${PROJECT_SOURCE_DIR}/src/cli/config_sync.cpp
  ${PROJECT_SOURCE_DIR}/src/cli/help.cpp
  ${PROJECT_SOURCE_DIR}/src/cli/plugin_cmd.cpp
  ${PROJECT_SOURCE_DIR}/src/core/ipc.cpp
  ${PROJECT_SOURCE_DIR}/src/core/ipc_client.cpp
  ${PROJECT_SOURCE_DIR}/src/core/process.cpp
  ${PROJECT_SOURCE_DIR}/src/script/module_loader.cpp
)
add_test(NAME ura-cli-types COMMAND ura-cli-tests types)
add_test(NAME ura-cli-eval-cmd COMMAND ura-cli-tests eval-cmd)
add_test(NAME ura-cli-plugin-source COMMAND ura-cli-tests plugin-source)
add_test(NAME ura-cli-plugins-json COMMAND ura-cli-tests plugins-json)
add_test(NAME ura-cli-plugin-install COMMAND ura-cli-tests plugin-install)
add_test(NAME ura-cli-plugin-upgrade COMMAND ura-cli-tests plugin-upgrade)
add_test(NAME ura-cli-help COMMAND ura-cli-tests help)
add_test(NAME ura-cli-completions-init COMMAND ura-cli-tests completions-init)
add_test(NAME ura-cli-errors COMMAND ura-cli-tests errors)

ura_add_test_executable(ura-script-tests
  ${URA_TEST_SOURCE_DIR}/script.cpp
  ${PROJECT_SOURCE_DIR}/src/script/engine.cpp
  ${PROJECT_SOURCE_DIR}/src/script/engine_bindings.cpp
  ${PROJECT_SOURCE_DIR}/src/script/engine_modules.cpp
  ${PROJECT_SOURCE_DIR}/src/script/js_value.cpp
  ${PROJECT_SOURCE_DIR}/src/script/module_loader.cpp
  ${PROJECT_SOURCE_DIR}/src/script/keybind_dispatch.cpp
)
target_compile_definitions(ura-script-tests PRIVATE
  URA_PLUGIN_DIR="${PROJECT_SOURCE_DIR}/plugins"
)
add_test(NAME ura-script-eval COMMAND ura-script-tests eval)
add_test(NAME ura-script-interrupt COMMAND ura-script-tests interrupt)
add_test(NAME ura-script-snapshot-command COMMAND ura-script-tests snapshot-command)
add_test(NAME ura-script-extension COMMAND ura-script-tests extension)
add_test(NAME ura-script-modules COMMAND ura-script-tests modules)
add_test(NAME ura-script-module-errors COMMAND ura-script-tests module-errors)
add_test(NAME ura-script-tag-api COMMAND ura-script-tests tag-api)
add_test(NAME ura-script-tag-marks COMMAND ura-script-tests tag-marks)
add_test(NAME ura-script-output-tags COMMAND ura-script-tests output-tags)
add_test(NAME ura-script-animation-fields COMMAND ura-script-tests animation-fields)
add_test(NAME ura-script-transition-hook COMMAND ura-script-tests transition-hook)
add_test(NAME ura-script-official-layouts COMMAND ura-script-tests official-layouts)
add_test(NAME ura-script-official-animations COMMAND ura-script-tests official-animations)
add_test(NAME ura-script-easing-validation COMMAND ura-script-tests easing-validation)
add_test(NAME ura-script-eval-isolation COMMAND ura-script-tests eval-isolation)
add_test(NAME ura-script-spawn-commands COMMAND ura-script-tests spawn-commands)
add_test(NAME ura-script-window-commands COMMAND ura-script-tests window-commands)
add_test(NAME ura-script-keybind-chords COMMAND ura-script-tests keybind-chords)
add_test(NAME ura-script-command-dispose COMMAND ura-script-tests command-dispose)
add_test(NAME ura-script-use-scope COMMAND ura-script-tests use-scope)
add_test(NAME ura-script-reload-from-disk COMMAND ura-script-tests reload-from-disk)
add_test(NAME ura-script-init-command COMMAND ura-script-tests init-script)
add_test(NAME ura-script-init-lookup COMMAND ura-script-tests init-lookup)
add_test(NAME ura-script-init-errors COMMAND ura-script-tests init-errors)
add_test(NAME ura-script-reload-validation COMMAND ura-script-tests reload-validation)
add_test(NAME ura-script-listener-options COMMAND ura-script-tests listener-options)
add_test(NAME ura-script-lifecycle-events COMMAND ura-script-tests lifecycle-events)
add_test(NAME ura-script-layout-change-event COMMAND ura-script-tests layout-change-event)
add_test(NAME ura-script-input-namespaces COMMAND ura-script-tests input-namespaces)
add_test(NAME ura-script-env-namespace COMMAND ura-script-tests env-namespace)
add_test(NAME ura-script-window-capabilities COMMAND ura-script-tests window-capabilities)
add_test(NAME ura-script-regex-rules COMMAND ura-script-tests regex-rules)
add_test(NAME ura-script-keybind-dispatch COMMAND ura-script-tests keybind-dispatch)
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
add_test(NAME ura-core-entity-pointer-bridge COMMAND ura-entity-tests pointer-bridge)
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
  ${PROJECT_SOURCE_DIR}/src/scene/animator.cpp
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
add_test(NAME ura-util-signal-group COMMAND ura-util-tests signal-group)
add_test(NAME ura-core-status COMMAND ura-util-tests status)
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
