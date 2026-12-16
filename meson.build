project(
  'rinha_backend',
  'c',
  version: '0.1.0',
  meson_version: '>=1.4.0',
  default_options: [
    'c_std=c23',
    'warning_level=2',
  ],
)

add_project_arguments(
  [
    '-D_POSIX_C_SOURCE=200809L',
    '-D_GNU_SOURCE',
    '-Wpedantic',
    '-Wshadow',
    '-Wconversion',
  ],
  language: 'c',
)

inc = include_directories('.')

yyjson_dep = dependency('yyjson')
libpq_dep = dependency('libpq')

rinha_core = static_library(
  'rinha_core',
  [
    'src/buf.c',
    'src/config.c',
    'src/http.c',
    'src/log.c',
    'src/migrate.c',
    'src/pg_pool.c',
    'src/server.c',
    'src/util.c',
    'src/people/handler.c',
    'src/people/person.c',
    'src/people/repository.c',
  ],
  include_directories: inc,
  dependencies: [yyjson_dep, libpq_dep],
)

rinha_core_dep = declare_dependency(
  include_directories: inc,
  link_with: rinha_core,
  dependencies: [yyjson_dep, libpq_dep],
)

executable(
  'rinha_server',
  'src/main.c',
  dependencies: [rinha_core_dep],
)

unit_tests = {
  'config_test': 'tests/config_test.c',
  'log_test': 'tests/log_test.c',
  'util_test': 'tests/util_test.c',
  'http_test': 'tests/http_test.c',
  'person_test': 'tests/people/person_test.c',
  'handler_test': 'tests/people/handler_test.c',
}

foreach name, src : unit_tests
  exe = executable(
    name,
    src,
    dependencies: [rinha_core_dep],
  )
  test(name, exe)
endforeach
