core_sources = files(
  '../src/config.c',
  '../src/capture.c',
  '../src/audio.c',
  '../src/encoder.c',
  '../src/stream.c',
  '../src/system_info.c',
)

test_config = executable('test-config',
  files('test_config.c', '../src/config.c'),
  include_directories: include_directories('../src'),
  dependencies: [glib, gobject, gio],
  install: false,
)
test('config', test_config)

test_engine = executable('test-engine',
  files('test_engine.c') + core_sources,
  include_directories: include_directories('../src'),
  dependencies: [gst, pulse, glib, gio, gobject, m, dl] + x11_dep,
  c_args: c_args,
  install: false,
)
test('engine', test_engine, timeout: 120)
