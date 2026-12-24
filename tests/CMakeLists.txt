set(URA_TEST_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR})

function(ura_add_test_executable target)
  add_executable(${target} ${ARGN} ${URA_PROTOCOL_HEADERS})
  ura_apply_common_options(${target})
  add_dependencies(${target} ura-generated-headers)
endfunction()





ura_add_test_executable(ura-cli-tests
  ${URA_TEST_SOURCE_DIR}/cli.cpp
  ${PROJECT_SOURCE_DIR}/src/cli/cli.cpp
  ${PROJECT_SOURCE_DIR}/src/cli/config_sync.cpp
  ${PROJECT_SOURCE_DIR}/src/cli/help.cpp
  ${PROJECT_SOURCE_DIR}/src/cli/plugin_cmd.cpp
  ${PROJECT_SOURCE_DIR}/src/core/ipc.cpp
  ${PROJECT_SOURCE_DIR}/src/core/ipc_client.cpp
  ${PROJECT_SOURCE_DIR}/src/util/json.cpp
  ${PROJECT_SOURCE_DIR}/src/core/process.cpp
  ${PROJECT_SOURCE_DIR}/src/script/module_loader.cpp
)
add_test(NAME ura-cli-types COMMAND ura-cli-tests types)
add_test(NAME ura-cli-eval-cmd COMMAND ura-cli-tests eval-cmd)
add_test(NAME ura-cli-cmd-dispatch COMMAND ura-cli-tests cmd-dispatch)
add_test(NAME ura-cli-plugin-source COMMAND ura-cli-tests plugin-source)
add_test(NAME ura-cli-plugins-json COMMAND ura-cli-tests plugins-json)
add_test(NAME ura-cli-plugins-json-malformed COMMAND ura-cli-tests plugins-json-malformed)
add_test(NAME ura-cli-plugins-json-types COMMAND ura-cli-tests plugins-json-types)
add_test(NAME ura-cli-plugin-install COMMAND ura-cli-tests plugin-install)
add_test(NAME ura-cli-plugin-upgrade COMMAND ura-cli-tests plugin-upgrade)
add_test(NAME ura-cli-plugin-init COMMAND ura-cli-tests plugin-init)
add_test(NAME ura-cli-plugin-install-no-toolchain COMMAND ura-cli-tests plugin-install-no-toolchain)
add_test(NAME ura-cli-help COMMAND ura-cli-tests help)
add_test(NAME ura-cli-completions-init COMMAND ura-cli-tests completions-init)
add_test(NAME ura-cli-errors COMMAND ura-cli-tests errors)

ura_add_test_executable(ura-script-engine-tests
  ${URA_TEST_SOURCE_DIR}/script_engine.cpp
  ${PROJECT_SOURCE_DIR}/src/script/engine.cpp
  ${PROJECT_SOURCE_DIR}/src/script/engine_bindings.cpp
  ${PROJECT_SOURCE_DIR}/src/script/engine_modules.cpp
  ${PROJECT_SOURCE_DIR}/src/script/js_value.cpp
  ${PROJECT_SOURCE_DIR}/src/script/module_loader.cpp
  ${PROJECT_SOURCE_DIR}/src/script/keybind_dispatch.cpp
)
add_test(NAME ura-script-interrupt COMMAND ura-script-engine-tests interrupt)
add_test(NAME ura-script-direct-queries COMMAND ura-script-engine-tests direct-queries)
add_test(NAME ura-script-extension COMMAND ura-script-engine-tests extension)
add_test(NAME ura-script-modules COMMAND ura-script-engine-tests modules)
add_test(NAME ura-script-module-errors COMMAND ura-script-engine-tests module-errors)
add_test(NAME ura-script-easing-validation COMMAND ura-script-engine-tests easing-validation)
add_test(NAME ura-script-eval-isolation COMMAND ura-script-engine-tests eval-isolation)
add_test(NAME ura-script-spawn-commands COMMAND ura-script-engine-tests spawn-commands)
add_test(NAME ura-script-scoped-shell-api COMMAND ura-script-engine-tests scoped-shell-api)
add_test(NAME ura-script-window-commands COMMAND ura-script-engine-tests window-commands)
add_test(NAME ura-script-keybind-chords COMMAND ura-script-engine-tests keybind-chords)
add_test(NAME ura-script-keybind-dispatch COMMAND ura-script-engine-tests keybind-dispatch)
add_test(NAME ura-script-command-dispose COMMAND ura-script-engine-tests command-dispose)
add_test(NAME ura-script-runtime-commands COMMAND ura-script-engine-tests runtime-commands)
add_test(NAME ura-script-layout-standalone COMMAND ura-script-engine-tests layout-standalone)
add_test(NAME ura-script-window-order COMMAND ura-script-engine-tests window-order)
add_test(NAME ura-script-layout-factory COMMAND ura-script-engine-tests layout-factory)
add_test(NAME ura-script-animation-standalone COMMAND ura-script-engine-tests animation-standalone)
add_test(NAME ura-script-use-scope COMMAND ura-script-engine-tests use-scope)
add_test(NAME ura-script-reload-from-disk COMMAND ura-script-engine-tests reload-from-disk)
add_test(NAME ura-script-init-lookup COMMAND ura-script-engine-tests init-lookup)
add_test(NAME ura-script-init-errors COMMAND ura-script-engine-tests init-errors)
add_test(NAME ura-script-reload-validation COMMAND ura-script-engine-tests reload-validation)
add_test(NAME ura-script-listener-options COMMAND ura-script-engine-tests listener-options)
add_test(NAME ura-script-lifecycle-events COMMAND ura-script-engine-tests lifecycle-events)
add_test(NAME ura-script-input-namespaces COMMAND ura-script-engine-tests input-namespaces)
add_test(NAME ura-script-env-namespace COMMAND ura-script-engine-tests env-namespace)
add_test(NAME ura-script-window-capabilities COMMAND ura-script-engine-tests window-capabilities)
add_test(NAME ura-script-regex-rules COMMAND ura-script-engine-tests regex-rules)
add_test(NAME ura-script-types COMMAND ura-script-engine-tests types)
add_test(NAME ura-script-timer-validation COMMAND ura-script-engine-tests timer-validation)
add_test(NAME ura-script-ondispose COMMAND ura-script-engine-tests ondispose)
add_test(NAME ura-script-multi-event COMMAND ura-script-engine-tests multi-event)
add_test(NAME ura-script-rect-helpers COMMAND ura-script-engine-tests rect-helpers)
add_test(NAME ura-script-toggle-helpers COMMAND ura-script-engine-tests toggle-helpers)
add_test(NAME ura-script-floating-geometry COMMAND ura-script-engine-tests floating-geometry)
add_test(NAME ura-script-use-passthrough COMMAND ura-script-engine-tests use-passthrough)
add_test(NAME ura-script-keybinds-introspection COMMAND ura-script-engine-tests keybinds-introspection)
add_test(NAME ura-script-state-events COMMAND ura-script-engine-tests state-events)
add_test(NAME ura-script-api-parity COMMAND ura-script-engine-tests api-parity)
add_test(NAME ura-script-window-rule-geometry COMMAND ura-script-engine-tests window-rule-geometry)
add_test(NAME ura-script-config-ergonomics COMMAND ura-script-engine-tests config-ergonomics)
set_tests_properties(ura-script-interrupt PROPERTIES TIMEOUT 10)

ura_add_test_executable(ura-script-plugins-tests
  ${URA_TEST_SOURCE_DIR}/script_plugins.cpp
  ${PROJECT_SOURCE_DIR}/src/script/engine.cpp
  ${PROJECT_SOURCE_DIR}/src/script/engine_bindings.cpp
  ${PROJECT_SOURCE_DIR}/src/script/engine_modules.cpp
  ${PROJECT_SOURCE_DIR}/src/script/js_value.cpp
  ${PROJECT_SOURCE_DIR}/src/script/module_loader.cpp
  ${PROJECT_SOURCE_DIR}/src/script/keybind_dispatch.cpp
)
target_compile_definitions(ura-script-plugins-tests PRIVATE
  URA_PLUGIN_DIR="${PROJECT_SOURCE_DIR}/plugins"
)
add_test(NAME ura-script-tag-api COMMAND ura-script-plugins-tests tag-api)
add_test(NAME ura-script-tag-marks COMMAND ura-script-plugins-tests tag-marks)
add_test(NAME ura-script-output-tags COMMAND ura-script-plugins-tests output-tags)
add_test(NAME ura-script-animation-fields COMMAND ura-script-plugins-tests animation-fields)
add_test(NAME ura-script-animation-tag-switch COMMAND ura-script-plugins-tests animation-tag-switch)
add_test(NAME ura-script-transition-hook COMMAND ura-script-plugins-tests transition-hook)
add_test(NAME ura-script-layout-change-event COMMAND ura-script-plugins-tests layout-change-event)
add_test(NAME ura-script-official-layouts COMMAND ura-script-plugins-tests official-layouts)
add_test(NAME ura-script-official-animations COMMAND ura-script-plugins-tests official-animations)
add_test(NAME ura-script-layout-strategies COMMAND ura-script-plugins-tests layout-strategies)
add_test(NAME ura-script-layout-scope-isolation COMMAND ura-script-plugins-tests layout-scope-isolation)
add_test(NAME ura-script-layout-remount COMMAND ura-script-plugins-tests layout-remount)
add_test(NAME ura-script-layout-controller COMMAND ura-script-plugins-tests layout-controller)
add_test(NAME ura-script-layout-window-order COMMAND ura-script-plugins-tests layout-window-order)
add_test(NAME ura-script-layout-command-sync COMMAND ura-script-plugins-tests layout-command-sync)
add_test(NAME ura-script-animation-controller COMMAND ura-script-plugins-tests animation-controller)
add_test(NAME ura-script-layout-pure-tiling COMMAND ura-script-plugins-tests layout-pure-tiling)
add_test(NAME ura-script-layout-config-blocks COMMAND ura-script-plugins-tests layout-config-blocks)
add_test(NAME ura-script-layout-keybind-routing COMMAND ura-script-plugins-tests layout-keybind-routing)
add_test(NAME ura-script-layout-dispatch-register COMMAND ura-script-plugins-tests layout-dispatch-register)
add_test(NAME ura-script-scrolling-width-keys COMMAND ura-script-plugins-tests scrolling-width-keys)
add_test(NAME ura-script-animation-dynamic-style COMMAND ura-script-plugins-tests animation-dynamic-style)
add_test(NAME ura-script-layout-animation-hooks COMMAND ura-script-plugins-tests layout-animation-hooks)
add_test(NAME ura-script-animation-hooks COMMAND ura-script-plugins-tests animation-hooks)
add_test(NAME ura-script-layout-keybinds COMMAND ura-script-plugins-tests layout-keybinds)
add_test(NAME ura-script-keybind-rewire COMMAND ura-script-plugins-tests keybind-rewire)
add_test(NAME ura-script-animation-styles COMMAND ura-script-plugins-tests animation-styles)
add_test(NAME ura-script-window-map-layout-animation-target COMMAND ura-script-plugins-tests window-map-layout-animation-target)

ura_add_test_executable(ura-process-tests
  ${URA_TEST_SOURCE_DIR}/process.cpp
  ${PROJECT_SOURCE_DIR}/src/core/process.cpp
)
add_test(NAME ura-process-spawn-fast-nonzero COMMAND ura-process-tests spawn-fast-nonzero)
add_test(NAME ura-process-spawn-probe-fallback COMMAND ura-process-tests spawn-probe-fallback)
add_test(NAME ura-process-spawn-probe-cached COMMAND ura-process-tests spawn-probe-cached)
add_test(NAME ura-process-spawn-sync-sigchld COMMAND ura-process-tests spawn-sync-sigchld)
set_tests_properties(
  ura-process-spawn-fast-nonzero
  ura-process-spawn-probe-fallback
  ura-process-spawn-probe-cached
  ura-process-spawn-sync-sigchld
  PROPERTIES TIMEOUT 15
)

ura_add_test_executable(ura-ipc-tests
  ${URA_TEST_SOURCE_DIR}/ipc.cpp
  ${PROJECT_SOURCE_DIR}/src/core/ipc.cpp
  ${PROJECT_SOURCE_DIR}/src/core/ipc_client.cpp
  ${PROJECT_SOURCE_DIR}/src/util/json.cpp
)
add_test(NAME ura-ipc-ping-methods COMMAND ura-ipc-tests ping-methods)
add_test(NAME ura-ipc-unknown-method COMMAND ura-ipc-tests unknown-method)
add_test(NAME ura-ipc-malformed-json COMMAND ura-ipc-tests malformed-json)
add_test(NAME ura-ipc-async-reply COMMAND ura-ipc-tests async-reply)
add_test(NAME ura-ipc-events COMMAND ura-ipc-tests events)
add_test(NAME ura-ipc-socket-path COMMAND ura-ipc-tests socket-path)
add_test(NAME ura-ipc-socket-cleanup COMMAND ura-ipc-tests socket-cleanup)
add_test(NAME ura-ipc-socket-already-live COMMAND ura-ipc-tests socket-already-live)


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
add_test(NAME ura-scene-layout-order COMMAND ura-scene-tests layout-order)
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
add_test(NAME ura-animation-settle-snap COMMAND ura-animation-tests settle-snap)
add_test(NAME ura-animation-timeout COMMAND ura-animation-tests timeout)
add_test(NAME ura-animation-opacity COMMAND ura-animation-tests opacity)
add_test(NAME ura-animation-opacity-retarget COMMAND ura-animation-tests opacity-retarget)
add_test(NAME ura-animation-transition-move-merge COMMAND ura-animation-tests transition-move-merge)
add_test(NAME ura-animation-destroy-on-finish COMMAND ura-animation-tests destroy-on-finish)
add_test(NAME ura-animation-rotation COMMAND ura-animation-tests rotation)
add_test(NAME ura-animation-commit-deadline-timer COMMAND ura-animation-tests commit-deadline-timer)

ura_add_test_executable(ura-frame-planner-tests
  ${URA_TEST_SOURCE_DIR}/frame_planner.cpp
  ${PROJECT_SOURCE_DIR}/src/render/planner.cpp
)
add_test(NAME ura-frame-planner COMMAND ura-frame-planner-tests)

ura_add_test_executable(ura-util-tests
  ${URA_TEST_SOURCE_DIR}/util.cpp
  ${PROJECT_SOURCE_DIR}/src/core/entity.cpp
  ${PROJECT_SOURCE_DIR}/src/util/tag.cpp
)
add_test(NAME ura-util-strings COMMAND ura-util-tests strings)
add_test(NAME ura-util-rgb COMMAND ura-util-tests rgb)
add_test(NAME ura-util-keybinding COMMAND ura-util-tests keybinding)
add_test(NAME ura-util-signal-group COMMAND ura-util-tests signal-group)
add_test(NAME ura-util-tag COMMAND ura-util-tests tag)
add_test(NAME ura-util-entity-bridge COMMAND ura-util-tests entity-bridge)
ura_add_test_executable(ura-hierro-renderer-tests
  ${URA_TEST_SOURCE_DIR}/hierro_renderer.cpp
  ${PROJECT_SOURCE_DIR}/src/render/compositor.cpp
  ${URA_RENDER_SOURCES}
)
add_test(NAME ura-hierro-renderer COMMAND ura-hierro-renderer-tests)
set_tests_properties(ura-hierro-renderer PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

ura_add_test_executable(ura-frame-renderer-tests
  ${URA_TEST_SOURCE_DIR}/frame_renderer.cpp
  ${PROJECT_SOURCE_DIR}/src/render/compositor.cpp
  ${URA_RENDER_SOURCES}
)
add_test(NAME ura-frame-renderer COMMAND ura-frame-renderer-tests)
set_tests_properties(ura-frame-renderer PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)

ura_add_test_executable(ura-seat-tests
  ${URA_TEST_SOURCE_DIR}/seat.cpp
  ${URA_PLUGIN_SOURCES}
  ${URA_GENERATED_SOURCES}
)
target_compile_definitions(ura-seat-tests PRIVATE
  URA_PLUGIN_DIR="${PROJECT_SOURCE_DIR}/plugins"
)
add_test(NAME ura-seat-keyboard-config COMMAND ura-seat-tests keyboard-config)
add_test(NAME ura-seat-keyboard-locked-and-repeat COMMAND ura-seat-tests keyboard-locked-and-repeat)
add_test(NAME ura-seat-keybind-ignore-lock-modifiers COMMAND ura-seat-tests keybind-ignore-lock-modifiers)
add_test(NAME ura-seat-cursor-drag-and-theme COMMAND ura-seat-tests cursor-drag-and-theme)
add_test(NAME ura-seat-cursor-drag-events COMMAND ura-seat-tests cursor-drag-events)
add_test(NAME ura-seat-swipe-events COMMAND ura-seat-tests seat-swipe-events)
add_test(NAME ura-seat-input-partial-config COMMAND ura-seat-tests input-partial-config)
add_test(NAME ura-seat-tag-switch-lru COMMAND ura-seat-tests tag-switch-lru)
add_test(NAME ura-seat-virtual-keyboard-enter COMMAND ura-seat-tests virtual-keyboard-enter)
add_test(NAME ura-seat-keybind-flush COMMAND ura-seat-tests keybind-flush)
add_test(NAME ura-seat-toplevel-fullscreen COMMAND ura-seat-tests toplevel-fullscreen)
add_test(NAME ura-seat-toplevel-script-geometry-animation COMMAND ura-seat-tests toplevel-script-geometry-animation)
add_test(NAME ura-seat-toplevel-map-before-commit COMMAND ura-seat-tests toplevel-map-before-commit)
add_test(NAME ura-seat-toplevel-layout-order-batch COMMAND ura-seat-tests toplevel-layout-order-batch)

ura_add_test_executable(ura-plugins-tests
  ${URA_TEST_SOURCE_DIR}/plugins.cpp
  ${URA_PLUGIN_SOURCES}
  ${URA_GENERATED_SOURCES}
)
add_test(NAME ura-plugins COMMAND ura-plugins-tests)
set_tests_properties(ura-plugins PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
