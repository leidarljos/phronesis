# SPDX-License-Identifier: MIT
#
# phronesis: Cap'n language in-process (lib) + cmocka.
# Callers FFI with policy.capnp bodies.

project(
  'phronesis',
  'c',
  version: run_command(
    'bash',
    '-c',
    'tr -d "[:space:]" < VERSION',
    check: true,
  ).stdout().strip(),
  license: 'MIT',
  # meson_version >=1.3 (wrap / schema codegen).
  meson_version: '>=1.3.0',
  default_options: [
    'c_std=gnu11',
    'warning_level=2',
    'werror=true',
    'buildtype=release',
    'default_library=both',
    # Libraries in $prefix/lib on every host, so an embedder that links the
    # static archives finds them at one path. Distros pass --libdir.
    'libdir=lib',
  ],
)

pkg = import('pkgconfig')
ver = meson.project_version()
soversion = ver.split('.')[0]

cc = meson.get_compiler('c')
add_project_arguments('-D_GNU_SOURCE', language: 'c')

inc = include_directories(
  'include',
  'src',
  'tests',
)

# cmocka for unit tests (CI + Mull). The library itself only needs
# c-capnproto, so a build with no cmocka builds and installs everything
# else (-Dtests=disabled skips them on purpose).
cmocka_dep = dependency('cmocka', required: get_option('tests'))

# The WebAssembly playground: playground/wasm/meson.build.
playground = get_option('playground')
if get_option('playground_trace') and not playground
  error('playground_trace=true needs playground=true')
endif

# Cap'n C runtime: system pkg-config, else public wrap (HaoZeke/c-capnproto).
# The playground compiles the runtime for wasm32 from the wrap's sources, and
# the generated schema code has to match them, so it takes both from the wrap.
capn_from_wrap = playground
capnpc_from_wrap = playground
if not playground
  capn_c_dep = dependency('c-capnproto', required: false)
  capnpc_c = find_program('capnpc-c', required: false)
  capn_from_wrap = not capn_c_dep.found()
  capnpc_from_wrap = not capnpc_c.found()
endif
if capn_from_wrap or capnpc_from_wrap
  capn_sp = subproject(
    'c-capnproto',
    default_options: ['enable_tests=false', 'fuzz=false'],
  )
  if capn_from_wrap
    capn_c_dep = capn_sp.get_variable('libcapnp_dep')
  endif
  if capnpc_from_wrap
    capnpc_c = capn_sp.get_variable('capnpc_c')
  endif
  message('c-capnproto via wrap')
else
  message('c-capnproto via pkg-config')
endif
# The pinned wrap's capnpc-c types List(Text) as capn_ptr_list. The
# 0.1 pkg-config capnpc-c types it as capn_ptr. The flag follows the
# generator, which is what writes policy.capnp.h.
argv_is_list = capnpc_from_wrap
if not argv_is_list and capn_c_dep.type_name() != 'internal'
  argv_is_list = cc.compiles(
    '#include <capnp_c.h>\ncapn_ptr_list x;',
    dependencies: capn_c_dep,
    name: 'List(Text) is capn_ptr_list',
  )
endif
if argv_is_list
  add_project_arguments('-DPHRONESIS_ARGV_LIST=1', language: 'c')
endif
capnp = find_program('capnp', required: true)
gen_capnp = find_program('scripts/gen-capnp-c.sh', required: true)

check_version = find_program('scripts/check-version.sh', required: true)
run_command(check_version, check: true)

fs = import('fs')

# --- Mull mutation testing (optional, Clang-only) -------------------------
# Enable:  CC=clang-19 meson setup build-mull -Dmutation=true -Dbuildtype=debug
# Run:     meson compile -C build-mull mutation
mull_c_args = []
if get_option('mutation')
  if cc.get_id() != 'clang'
    error('mutation=true requires Clang as the C compiler (set CC=clang-N)')
  endif
  mull_runner = find_program(
    'mull-runner-19',
    'mull-runner-18',
    'mull-runner-20',
    'mull-runner',
    required: true,
  )
  mull_plugin = get_option('mull_pass_plugin')
  if mull_plugin == ''
    # Derive /usr/lib/mull-ir-frontend-N from mull-runner-N (override with option).
    runner_base = fs.name(mull_runner.full_path())
    ver_suffix = runner_base.replace('mull-runner-', '').replace('mull-runner', '')
    if ver_suffix != ''
      cand = '/usr/lib/mull-ir-frontend-' + ver_suffix
      if fs.exists(cand)
        mull_plugin = cand
      endif
    endif
  endif
  if mull_plugin == '' or not fs.exists(mull_plugin)
    error(
      'mutation=true: set -Dmull_pass_plugin=/path/to/mull-ir-frontend-N '
      + '(or install Mull so /usr/lib/mull-ir-frontend-N exists)',
    )
  endif
  mull_c_args = [
    '-fpass-plugin=' + mull_plugin,
    '-g',
    '-grecord-command-line',
    '-O0',
  ]
  message('Mull mutation: runner=@0@ plugin=@1@'.format(
    mull_runner.full_path(),
    mull_plugin,
  ))
endif

# Public Cap'n interface for this library is schema/policy.capnp +
# schema/util.capnp (codegen: scripts/gen-capnp-c.sh). session.capnp is seat,
# not compiled here. Override with -Dschema_dir= when injecting another tree.
schema_dir_opt = get_option('schema_dir')
if schema_dir_opt != ''
  schema_root = schema_dir_opt
else
  schema_root = meson.current_source_dir() / 'schema'
endif
if not fs.is_file(schema_root / 'policy.capnp') or not fs.is_file(
  schema_root / 'util.capnp',
)
  error(
    'Cap\'n interface incomplete under @0@ (need policy.capnp + util.capnp)'.format(
      schema_root,
    ),
  )
endif
message('Cap\'n interface: schemadir=@0@'.format(schema_root))

# policy imports util — gen script stages both .capnp and emits C into OUTDIR.
# Outputs 4–5 are installable staged IDL (avoids subproject install sandbox).
# The generated C and its headers go to $datadir/phronesis/c, so an embedder
# that builds a ShellCheck with c-capnproto compiles the same schema code
# this library was built with.
schema_gen = custom_target(
  'policy_capnp',
  output: [
    'policy.capnp.c',
    'policy.capnp.h',
    'util.capnp.c',
    'util.capnp.h',
    'policy.capnp',
    'util.capnp',
  ],
  command: [
    gen_capnp,
    schema_root,
    '@OUTDIR@',
    capnpc_c,
  ],
  depend_files: [
    schema_root / 'policy.capnp',
    schema_root / 'util.capnp',
  ],
  build_by_default: true,
  install: true,
  install_dir: [
    get_option('datadir') / 'phronesis' / 'c',
    get_option('datadir') / 'phronesis' / 'c',
    get_option('datadir') / 'phronesis' / 'c',
    get_option('datadir') / 'phronesis' / 'c',
    get_option('datadir') / 'phronesis',
    get_option('datadir') / 'phronesis',
  ],
)

schema_inc = include_directories('.')
janet_inc = include_directories('third_party/janet')

# External HaoZeke/capnp-janet: do not vendor that tree here.
# Link libcapnp_janet; compile janet_mod.c into this host (Janet amalgamation).
# Prefer a local subproject/wrap for dogfood; otherwise system pkg-config.
# Always forcing subproject() breaks when pkg-config already resolved the dep
# (Meson cannot re-override it) and forces distros to ship a second copy.
# The playground needs the subproject: it compiles these sources for wasm32.
capnp_janet_sp = subproject('capnp-janet', required: playground)
if capnp_janet_sp.found()
  capnp_janet_dep = capnp_janet_sp.get_variable('capnp_janet_dep')
  capnp_janet_mod_src = capnp_janet_sp.get_variable('capnp_janet_mod_src')
  message('capnp-janet via subproject')
else
  capnp_janet_dep = dependency('capnp-janet', required: true)
  mod_path = get_option('capnp_janet_mod')
  if mod_path == ''
    mod_path = capnp_janet_dep.get_variable('janet_mod', default_value: '')
  endif
  if mod_path == ''
    error(
      'capnp-janet found via pkg-config but janet_mod.c path is unknown. '
      + 'Pass -Dcapnp_janet_mod=/path/to/janet_mod.c, set pkg-config variable '
      + 'janet_mod on capnp-janet.pc, or provide subprojects/capnp-janet '
      + '(wrap or monorepo checkout).',
    )
  endif
  if not fs.is_file(mod_path)
    error('capnp_janet_mod is not a file: @0@'.format(mod_path))
  endif
  message('capnp-janet via pkg-config; janet_mod=@0@'.format(mod_path))
  # Absolute path is a valid Meson source; hosts own the Janet amalgamation.
  capnp_janet_mod_src = [mod_path]
endif

# The policy core. The playground compiles the same list for wasm32.
core_srcs = files(
  'src/paths.c',
  'src/action_log.c',
  'src/cgroup.c',
  'src/policy.c',
  'src/policy_reason.c',
  'src/policy_janet.c',
  'src/beneath.c',
  # TRACE ring: empty TU unless -DPHRONESIS_TRACE=1 (playground only).
  'src/policy_trace.c',
  'src/supervisor.c',
  'src/version.c',
  'src/capnp_api.c',
)
lib_srcs = core_srcs + [schema_gen] + capnp_janet_mod_src

# Host-owned Janet amalgamation (pack VM). capnp-janet stays external.
janet_amalg = static_library(
  'janet_amalg',
  files('third_party/janet/janet.c'),
  include_directories: janet_inc,
  c_args: [
    '-Wno-error',
    '-Wno-implicit-function-declaration',
    '-Wno-unused-parameter',
    '-Wno-sign-compare',
    '-DJANET_API=',
    '-DJANET_NO_PROCESSES',
    '-DJANET_SPAWN_NO_CHDIR',
  ],
  pic: true,
)

m_dep = cc.find_library('m', required: true)
dl_dep = cc.find_library('dl', required: true)
thread_dep = dependency('threads')

# Product Janet packs (shell-check + audio-check + pure lib/). Installed so
# seats load law with no PHRONESIS_JANET_PACK env. Default path is baked
# into the library as PHRONESIS_DEFAULT_JANET_PACK.
policy_pack_install = get_option('datadir') / 'phronesis' / 'policy'
install_data(
  'schema/SCHEMA_PIN',
  install_dir: get_option('datadir') / 'phronesis',
)
install_data(
  'policy/shell.janet',
  'policy/seat.janet',
  install_dir: policy_pack_install,
)
install_subdir(
  'policy/lib',
  install_dir: policy_pack_install,
  strip_directory: false,
)
default_janet_pack = get_option('prefix') / policy_pack_install / 'shell.janet'
message('Default Janet pack: @0@'.format(default_janet_pack))

# Default-hidden visibility: only PHRONESIS_API symbols leave the .so.
# Tests link the static archive so they can exercise internal helpers without
# exporting those helpers to embedders.
phronesis_lib = library(
  'phronesis',
  lib_srcs,
  include_directories: [inc, schema_inc, janet_inc],
  dependencies: [capn_c_dep, capnp_janet_dep, m_dep, dl_dep, thread_dep],
  link_with: janet_amalg,
  version: ver,
  soversion: soversion,
  install: true,
  # The Cap'n runtime libraries sit beside the installed library.
  install_rpath: '$ORIGIN',
  gnu_symbol_visibility: 'hidden',
  c_args: mull_c_args + [
    '-DJANET_API=',
    '-DPHRONESIS_DEFAULT_JANET_PACK="@0@"'.format(default_janet_pack),
  ],
)

# Each entry pack also ships compiled: the image holds its closures, so a
# fresh process loads the law without the boot image or the compiler. The
# library checks the image against the installed sources and compiles them
# when it does not match.
pack_image_tool = executable(
  'phronesis-pack-image',
  files('src/pack_image_main.c'),
  include_directories: [inc, schema_inc, janet_inc],
  link_with: [phronesis_lib.get_static_lib(), janet_amalg],
  dependencies: [capn_c_dep, capnp_janet_dep, m_dep, dl_dep, thread_dep],
  c_args: ['-DJANET_API='],
  install: false,
)
pack_lib_sources = files(
  run_command('sh', '-c', 'ls policy/lib/*.janet', check: true).stdout().strip().split('\n'),
)
foreach entry : ['shell', 'seat']
  custom_target(
    entry + '-jimage',
    input: 'policy' / entry + '.janet',
    output: entry + '.jimage',
    command: [pack_image_tool, '@INPUT@', '@OUTPUT@'],
    depend_files: pack_lib_sources,
    install: true,
    install_dir: policy_pack_install,
  )
endforeach

install_headers(
  'include/phronesis/supervisor.h',
  subdir: 'phronesis',
)

# Cap'n IDL for embedders: installed from schema_gen staged outputs (above).

pkg.generate(
  phronesis_lib,
  name: 'phronesis',
  description: 'In-process policy library (Cap\'n FFI + C ABI)',
  filebase: 'phronesis',
  subdirs: '.',
  requires: 'c-capnproto, capnp-janet',
  variables: [
    'schemadir=${prefix}/share/phronesis',
    'cdir=${prefix}/share/phronesis/c',
    'packdir=${prefix}/share/phronesis/policy',
  ],
)

cli = executable(
  'phronesis',
  files('src/phronesis.c'),
  include_directories: inc,
  link_with: phronesis_lib,
  dependencies: [capn_c_dep],
  install: true,
  # The installed binary finds libphronesis under the prefix, not the build tree.
  install_rpath: '$ORIGIN/../' + get_option('libdir'),
)

example = executable(
  'example_minimal',
  files('examples/c/minimal.c'),
  include_directories: inc,
  link_with: phronesis_lib,
  dependencies: [capn_c_dep],
  install: false,
)

if cmocka_dep.found()
  supervisor_test = executable(
    'supervisor_test',
    [schema_gen] + files(
      'tests/harness.c',
      'tests/test_paths.c',
      'tests/test_lifecycle.c',
      'tests/test_kill_tree.c',
      'tests/test_action_log.c',
      'tests/test_persist.c',
      'tests/test_policy.c',
      'tests/test_pack_lib.c',
      'tests/test_shell_pack.c',
      'tests/test_version.c',
      'tests/test_capnp_ffi.c',
      'tests/test_main.c',
    ),
    include_directories: [inc, schema_inc, janet_inc],
    # Static so tests can use a few internal helpers without exporting them on the .so.
    link_with: [phronesis_lib.get_static_lib(), janet_amalg],
    dependencies: [cmocka_dep, capn_c_dep, capnp_janet_dep, m_dep, dl_dep, thread_dep],
    c_args: ['-Wno-format-truncation', '-DJANET_API='] + mull_c_args,
    install: false,
  )

  test(
    'cmocka',
    supervisor_test,
    protocol: 'exitcode',
    timeout: 120,
    workdir: meson.project_source_root(),
    env: {
      'PHRONESIS_BUILD_DIR': meson.project_build_root(),
      'PHRONESIS_SOURCE_ROOT': meson.project_source_root(),
      'PHRONESIS_PACK_ROOT': meson.project_source_root() / 'policy',
    },
  )
endif

# Product link-line for the shipped .so (export + Cap'n runtime + no peer stack).
bash = find_program('bash', required: true)
test(
  'shared_link',
  bash,
  args: [meson.project_source_root() / 'scripts/check_shared_link.sh'],
  env: {'PHRONESIS_BUILD_DIR': meson.project_build_root()},
  depends: [phronesis_lib],
  workdir: meson.project_source_root(),
)

if get_option('mutation') and cmocka_dep.found()
  # Optional mutation signal on policy/Cap'n. Soft on survivors until Cap'n
  # fail-closed asserts own more of the kill set.
  mull_report_dir = meson.current_build_dir() / 'mull-report'
  run_target(
    'mutation',
    command: [
      mull_runner,
      '--timeout', '15000',
      '--allow-surviving',
      '--report-name', 'phronesis',
      '--report-dir', mull_report_dir,
      '--reporters', 'Elements',
      '--reporters', 'IDE',
      supervisor_test,
    ],
    depends: [supervisor_test],
    env: {
      'MULL_CONFIG': meson.project_source_root() / 'mull.yml',
      'PHRONESIS_BUILD_DIR': meson.project_build_root(),
      # Shell pack tests resolve policy/shell.janet via PHRONESIS_SOURCE_ROOT.
      'PHRONESIS_SOURCE_ROOT': meson.project_source_root(),
      'PHRONESIS_PACK_ROOT': meson.project_source_root() / 'policy',
    },
  )
endif

alias_target('lib', phronesis_lib)
alias_target('cli', cli)
alias_target('example', example)
if cmocka_dep.found()
  alias_target('tests', supervisor_test)
endif

if playground
  subdir('playground/wasm')
endif
