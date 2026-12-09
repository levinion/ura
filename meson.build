project(
  'ura',
  ['c', 'cpp'],
  version: '0.3.3',
  meson_version: '>=1.8.0',
  default_options: [
    'cpp_std=c++26',
    'warning_level=2',
    'buildtype=release',
    'prefix=/usr',
    'sysconfdir=/etc',
  ],
)

cc = meson.get_compiler('cpp')
fs = import('fs')

renderer = get_option('renderer')

entt_dep = dependency('entt', required: false)
if not entt_dep.found()
  if not cc.has_header('entt/entt.hpp')
    error('EnTT headers not found')
  endif
  entt_dep = declare_dependency()
endif

glaze_dep = declare_dependency()
if not cc.has_header('glaze/glaze.hpp')
  error('Glaze headers not found')
endif

add_project_arguments(
  '-DURA_PROJECT_VERSION="' + meson.project_version() + '"',
  '-DWLR_USE_UNSTABLE',
  '-DSPDLOG_NO_EXCEPTIONS',
  '-DCXXOPTS_NO_EXCEPTIONS',
  language: ['c', 'cpp'],
)
add_project_arguments(
  '-fno-exceptions',
  '-Wno-unused-parameter',
  '-Wno-array-bounds',
  '-Wno-keyword-macro',
  language: 'cpp',
)

deps = [
  dependency('wlroots-0.20'),
  dependency('wayland-server'),
  dependency('xkbcommon'),
  dependency('luajit'),
  dependency('libnotify'),
  dependency('spdlog'),
  dependency('libinput'),
  dependency('cxxopts'),
  dependency('gbm'),
  dependency('libdrm'),
  dependency('pixman-1'),
  dependency('threads'),
  entt_dep,
  glaze_dep,
  dependency('sol2', fallback: ['sol2', 'sol2_dep']),
]

backend_sources = []
backend_generated = []

if renderer == 'hierro'
  add_project_arguments('-DURA_RENDERER_HIERRO=1', language: ['c', 'cpp'])
  add_project_arguments('-DVULKAN_HPP_NO_EXCEPTIONS', language: 'cpp')

  vulkan_dep = dependency('vulkan')

  hierro_native_dep = dependency('hierro-native', required: false)
  if not hierro_native_dep.found()
    cmake = import('cmake')
    hierro_opts = cmake.subproject_options()
    hierro_opts.add_cmake_defines({
      'HIERRO_BUILD_TESTS': 'OFF',
      'HIERRO_BUILD_EXAMPLES': 'OFF',
      'HIERRO_BUILD_SCENE': 'OFF',
      'HIERRO_BUILD_DEBUG_UI': 'OFF',
      'HIERRO_BUILD_AUDIO': 'OFF',
      'HIERRO_BUILD_PHYSICS2D': 'OFF',
    })
    hierro_sub = cmake.subproject('hierro', options: hierro_opts)
    hierro_native_dep = hierro_sub.dependency('hierro_vulkan_native')
    # The native interface target carries Vulkan/headers; the render target
    # carries the implementation symbols.
    hierro_render_dep = hierro_sub.dependency('hierro')
  else
    hierro_render_dep = declare_dependency()
  endif

  deps += [hierro_native_dep, hierro_render_dep, vulkan_dep, dependency('gdk-pixbuf-2.0')]

  backend_paths = run_command(
    'find',
    'src/render/hierro',
    '-type',
    'f',
    '-name',
    '*.cpp',
    check: true,
  ).stdout().strip().split('\n')
  backend_sources = files(backend_paths)

  slangc = find_program(
    'slangc',
    required: false,
    dirs: ['/opt/shader-slang-bin/bin', '/usr/local/bin'],
  )
  if not slangc.found()
    error('slangc is required for the hierro renderer backend')
  endif
  python3 = find_program('python3', required: true)
  embed_script = meson.current_source_dir() / 'src/render/hierro/shaders/embed_spirv.py'
  shader_include = files('src/render/hierro/shaders/hierro_bindless.slang')

  ura_quad_spv = custom_target(
    'ura-quad-spv',
    input: 'src/render/hierro/shaders/ura_quad.slang',
    output: ['ura_quad.spv', 'ura_quad.bindless.spv'],
    command: [
      python3,
      embed_script,
      'compile',
      slangc,
      '@INPUT@',
      '@OUTDIR@',
    ],
    depend_files: shader_include,
    build_by_default: true,
  )
  ura_quad_header = custom_target(
    'ura-quad-shader-header',
    input: ura_quad_spv,
    output: 'ura_quad_shaders.hpp',
    command: [python3, embed_script, 'embed', '@OUTDIR@'],
    build_by_default: true,
  )
  backend_generated = [ura_quad_header]
else
  deps += [
    dependency('egl'),
    dependency('glesv2'),
    dependency('raylib'),
  ]

  backend_paths = run_command(
    'find',
    'src/render/raylib',
    '-type',
    'f',
    '-name',
    '*.cpp',
    check: true,
  ).stdout().strip().split('\n')
  backend_sources = files(backend_paths)
endif

scanner = find_program('wayland-scanner')

protocol_xml = run_command(
  'find',
  'protocols',
  '-maxdepth',
  '1',
  '-type',
  'f',
  '-name',
  '*.xml',
  check: true,
).stdout().strip().split('\n')

protocol_headers = []
foreach xml : protocol_xml
  name = fs.stem(fs.name(xml))
  protocol_headers += custom_target(
    name + '-server-header',
    input: xml,
    output: name + '-protocol.h',
    command: [scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
  )
endforeach

ipc_protocol = custom_target(
  'ura-ipc-code',
  input: 'protocols/ura-ipc.xml',
  output: 'ipc.c',
  command: [scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

source_paths = run_command(
  'find',
  'src',
  '-type',
  'f',
  '-name',
  '*.cpp',
  '-not',
  '-path',
  'src/render/raylib/*',
  '-not',
  '-path',
  'src/render/hierro/*',
  check: true,
).stdout().strip().split('\n')

sources = files(source_paths) + backend_sources + backend_generated

include_dirs = include_directories('include', '.')

ura = executable(
  'ura',
  sources,
  ipc_protocol,
  protocol_headers,
  dependencies: deps,
  include_directories: include_dirs,
  install: true,
)

install_subdir('ura', install_dir: get_option('datadir'))
install_data(
  'assets/init.lua',
  install_dir: get_option('sysconfdir') / 'ura',
)
install_data(
  'assets/ura.desktop',
  install_dir: get_option('datadir') / 'wayland-sessions',
)
install_data(
  'assets/completions/zsh/_ura',
  'assets/completions/zsh/_ura-shell',
  'assets/completions/zsh/_ura-plugin',
  'assets/completions/zsh/_ura-cmd',
  install_dir: get_option('datadir') / 'zsh/site-functions',
)
install_data(
  'tools/scripts/ura-cmd',
  'tools/scripts/ura-plugin',
  'tools/scripts/ura-repl',
  install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x',
)

cargo = find_program('cargo', required: false)
if cargo.found()
  manifest = meson.project_source_root() / 'tools/ura-shell/Cargo.toml'
  ura_shell = custom_target(
    'ura-shell',
    output: 'ura-shell',
    command: [
      find_program('sh'),
      '-c',
      'cargo build --release --locked --manifest-path "$1" '
        + '&& cp "$(dirname "$1")/target/release/ura-shell" "$2"',
      'sh',
      manifest,
      '@OUTPUT@',
    ],
    build_by_default: true,
    depend_files: files(
      'tools/ura-shell/Cargo.toml',
      'tools/ura-shell/Cargo.lock',
      'tools/ura-shell/src/main.rs',
    ),
    install: true,
    install_dir: get_option('bindir'),
  )
endif

subdir('tests')
