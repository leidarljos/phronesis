# SPDX-License-Identifier: MIT
#
# The policy core as a WebAssembly module, from the sources and the schema
# code the library is built from. This build's compiler targets the host, so
# emcc runs through a generator and custom targets. -Dplayground_trace=true
# adds the trace ring.

emcc = find_program('emcc')
node = find_program('node', version: '>=20')

wrap_root = meson.global_source_root() / 'subprojects'

# janet.h itself turns off dynamic modules and processes for Emscripten.
wasm_args = [
  '-std=gnu11',
  '-O2',
  '-D_GNU_SOURCE',
  '-DPHRONESIS_PLAYGROUND=1',
  '-DJANET_API=',
  '-DJANET_SPAWN_NO_CHDIR',
  '-DJANET_NO_EV',
  '-DJANET_NO_NET',
  '-Wno-unused-parameter',
  '-Wno-sign-compare',
  '-I' + meson.project_source_root() / 'include',
  '-I' + meson.project_source_root() / 'src',
  '-I' + meson.project_source_root() / 'third_party/janet',
  '-I' + meson.project_build_root(),
  '-I' + wrap_root / 'capnp-janet/include',
  '-I' + wrap_root / 'c-capnproto/lib',
]
if argv_is_list
  wasm_args += '-DPHRONESIS_ARGV_LIST=1'
endif
if get_option('playground_trace')
  wasm_args += '-DPHRONESIS_TRACE=1'
endif

compile = wasm_args + ['-MD', '-MF', '@DEPFILE@', '-o', '@OUTPUT@', '-c']
wasm_objects = [
  generator(
    emcc,
    output: '@BASENAME@.o',
    depfile: '@BASENAME@.d',
    depends: schema_gen,
    arguments: compile + '@INPUT@',
  ).process(
    core_srcs,
    capnp_janet_mod_src,
    capnp_janet_sp.get_variable('lib_sources'),
    files('../../third_party/janet/janet.c', 'embind_api.c'),
  ),
]
# Meson 1.3 looks for a generated input of a generator in the wrong directory.
foreach name, source : {'policy.capnp': schema_gen[0], 'util.capnp': schema_gen[2]}
  wasm_objects += custom_target(
    'playground-' + name,
    input: source,
    output: name + '.o',
    depfile: name + '.d',
    command: [emcc, compile, '@INPUT@'],
  )
endforeach
# The wrap names its sources by path, and Meson takes no path below
# subprojects/ as an input here. The command names each one, and its depfile
# makes ninja track it.
foreach source : capn_sp.get_variable('libcapnp_src')
  name = fs.stem(source)
  wasm_objects += custom_target(
    'playground-' + name,
    output: name + '.o',
    depfile: name + '.d',
    command: [emcc, compile, wrap_root / 'c-capnproto' / source],
  )
endforeach

# What the module finds in its file system: the packs as they are installed,
# and seed/ for the rest (an extra pack, a workspace, a bound agent).
preload = [
  meson.current_source_dir() / 'seed@/',
  meson.project_source_root() / 'policy/shell.janet@/policy/shell.janet',
  meson.project_source_root() / 'policy/seat.janet@/policy/seat.janet',
  meson.project_source_root() / 'policy/lib@/policy/lib',
  meson.project_source_root() / 'playground/fixtures/shell/ok.py@/ws/ok.py',
]
preload_files = pack_lib_sources + files(
  '../../policy/seat.janet',
  '../../policy/shell.janet',
  '../fixtures/shell/ok.py',
  'seed/pd-runtime/agents/00000000000000010000000000000002.slot',
  'seed/policy/packs.d/extra-canary.janet',
  'seed/ws/bare.py',
)
if get_option('playground_trace')
  # lib/ loads in name order, so this file comes after the law it wraps.
  preload += meson.current_source_dir() / 'trace-spans.janet@/policy/lib/zz-trace-spans.janet'
  preload_files += files('trace-spans.janet')
endif
preload_args = []
foreach entry : preload
  preload_args += ['--preload-file', entry]
endforeach

playground_wasm = custom_target(
  'playground-wasm',
  input: wasm_objects,
  output: [
    'phronesis-playground.js',
    'phronesis-playground.wasm',
    'phronesis-playground.data',
  ],
  command: [
    emcc, '-O2', '@INPUT@',
    '-sMODULARIZE=1',
    '-sEXPORT_NAME=PolicydPlayground',
    '-sEXPORT_ES6=1',
    '-sENVIRONMENT=web,node',
    '-sEXPORTED_FUNCTIONS=' + ','.join([
      '_pd_supervisor_open',
      '_pd_supervisor_close',
      '_pd_check_shell',
      '_pd_check_path',
      '_pd_check_seat',
      '_pd_check_risk',
      '_pd_reload_shell_pack',
      '_pd_reload_pack_path',
      '_pd_read_decision',
      '_pd_clear_trace',
      '_pd_take_trace_json',
      '_pd_free',
      '_malloc',
      '_free',
    ]),
    '-sEXPORTED_RUNTIME_METHODS=' + ','.join([
      'ccall',
      'cwrap',
      'getValue',
      'setValue',
      'UTF8ToString',
      'stringToUTF8',
      'HEAPU8',
      'FS',
    ]),
    '-sALLOW_MEMORY_GROWTH=1',
    '-sINITIAL_MEMORY=67108864',
    '-sSTACK_SIZE=1048576',
    '-sFILESYSTEM=1',
    '-sFORCE_FILESYSTEM=1',
    '-sERROR_ON_UNDEFINED_SYMBOLS=1',
    preload_args,
    '-o', '@OUTPUT0@',
  ],
  depend_files: preload_files,
  build_by_default: true,
)

# Node before 20.19 reads the .js as an ES module only when a package.json
# beside it says that it is one.
configure_file(
  output: 'package.json',
  configuration: {'type': 'module'},
  output_format: 'json',
)

# Writes the request bytes of the fixtures that carry a `bin`.
executable(
  'export_shell_msg',
  files('../scripts/export_shell_msg.c'),
  schema_gen,
  include_directories: [inc, schema_inc],
  dependencies: capn_c_dep,
  build_by_default: false,
)

checks = {
  'playground_smoke': ['wasm-smoke.mjs'],
  'playground_parity': ['parity-node.mjs'],
}
if get_option('playground_trace')
  checks += {'playground_trace': ['wasm-smoke.mjs', '--expect-trace']}
else
  checks += {'playground_no_trace': ['wasm-smoke.mjs', '--expect-no-trace']}
endif
foreach name, check : checks
  test(
    name,
    node,
    args: check,
    env: {'PHRONESIS_PLAYGROUND_DIST': meson.current_build_dir()},
    depends: playground_wasm,
    workdir: meson.project_source_root() / 'playground/scripts',
  )
endforeach
