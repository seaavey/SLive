project('seaavey-live', 'c',
  version: '0.1.0',
  meson_version: '>= 0.60',
  default_options: ['warning_level=2', 'c_std=gnu11'],
)

gnome = import('gnome')
pkgconfig = import('pkgconfig')

cc = meson.get_compiler('c')

gtk4 = dependency('gtk4', version: '>= 4.14')
gst = dependency('gstreamer-1.0')
gst_base = dependency('gstreamer-base-1.0', required: false)
pulse = dependency('libpulse')
glib = dependency('glib-2.0')
gio = dependency('gio-2.0')
gobject = dependency('gobject-2.0')
m = cc.find_library('m', required: false)
dl = cc.find_library('dl', required: false)

x11 = dependency('x11', required: false)
x11_dep = []
if x11.found()
  x11_dep = [x11]
endif

c_args = []
if x11.found()
  c_args += '-DHAVE_X11'
endif

resources = gnome.compile_resources(
  'slres',
  'data/sl.gresource.xml',
  source_dir: 'data',
  c_name: 'sl_res',
)

sources = files(
  'src/main.c',
  'src/application.c',
  'src/window.c',
  'src/preview.c',
  'src/config.c',
  'src/capture.c',
  'src/audio.c',
  'src/encoder.c',
  'src/stream.c',
  'src/system_info.c',
  'src/selftest.c',
)

executable('seaavey-live',
  sources, resources,
  include_directories: include_directories('src'),
  dependencies: [gtk4, gst, pulse, glib, gio, gobject, m, dl] + x11_dep,
  c_args: c_args,
  install: true,
)

install_data('data/id.seaavey.Live.desktop', install_dir: get_option('datadir') / 'applications')
install_data('data/id.seaavey.Live.appdata.xml', install_dir: get_option('datadir') / 'metainfo')
install_data('data/icons/id.seaavey.Live.svg',
  install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps',
)

subdir('tests')
