project('afloat-native', 'c', 'cpp', meson_version: '>=1.1',
  default_options: ['cpp_std=c++23', 'buildtype=release', 'optimization=2'])

# Staged read-only links to Noctalia v5.7.0 and the existing Afloat checkout.
noctalia_ui_build_codecs = true
subdir('lib')

scanner = find_program('wayland-scanner')
layer = []
foreach mode, suffix : {'client-header':'h', 'private-code':'c'}
  layer += custom_target('layer-shell-' + mode,
    input: 'wlr-layer-shell-unstable-v1.xml', output: 'layer-shell.' + suffix,
    command: [scanner, mode, '@INPUT@', '@OUTPUT@'])
endforeach
categories = custom_target('application-categories',
  input: 'afloat/services/launcher/LauncherCategories.js', output: 'categories.inc',
  command: [find_program('python3'), files('src/categories.py'), '@INPUT@', '@OUTPUT@'])

executable('afloat-native', 'src/main.cpp', 'src/audio.cpp', 'src/tray.cpp', 'src/controls.cpp',
  'src/niri.cpp', 'src/bar.cpp', 'src/bar_state.cpp', 'src/apps.cpp', 'src/panel.cpp',
  'src/notices.cpp', 'src/cards.cpp', 'src/media.cpp', 'src/sources.cpp', categories, layer,
  dependencies: [noctalia_ui_codecs_dep, dependency('gio-unix-2.0'), dependency('threads'), dependency('libpulse')],
  cpp_args: ['-DAFLOAT_ICONS="' + meson.current_source_dir() / 'afloat/modules/lazerbar/icons' + '"',
             '-DNOCTALIA_ASSETS="' + noctalia_ui_assets_dir + '"'])
