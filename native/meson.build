project('afloat-native', 'c', 'cpp', meson_version: '>=1.1',
  default_options: ['cpp_std=c++23', 'buildtype=release', 'optimization=2'])

# Private Noctalia v5.7.0 export with the Afloat input presentation hook.
noctalia_ui_build_codecs = true
subdir('noctalia/lib')

scanner = find_program('wayland-scanner')
layer = []
foreach mode, suffix : {'client-header':'h', 'private-code':'c'}
  layer += custom_target('layer-shell-' + mode,
    input: 'wlr-layer-shell-unstable-v1.xml', output: 'layer-shell.' + suffix,
    command: [scanner, mode, '@INPUT@', '@OUTPUT@'])
endforeach
categories = custom_target('application-categories',
  input: 'afloat/services/launcher/LauncherCategories.js', output: ['categories.inc', 'clipboard.inc'],
  command: [find_program('python3'), files('src/categories.py'), '@INPUT@', '@OUTPUT@'])

executable('afloat-native', 'src/main.cpp', 'src/audio.cpp', 'src/tray.cpp', 'src/controls.cpp', 'src/devices.cpp',
  'noctalia/lib/system/icon_resolver.cpp', 'noctalia/lib/system/freedesktop_key_file.cpp',
  'src/niri.cpp', 'src/bar.cpp', 'src/bar_state.cpp', 'src/config_snapshot.cpp', 'src/config_store.cpp', 'src/config_lease.cpp', 'src/layout_edit.cpp', 'src/apps.cpp', 'src/launch_history.cpp', 'src/panel.cpp', 'src/preferences.cpp', 'src/standalone_prefs.cpp',
  'src/notices.cpp', 'src/cards.cpp', 'src/media.cpp', 'src/sources.cpp', 'src/spectrum.cpp', 'src/wallpaper.cpp', 'src/palette.cpp', categories, layer,
  dependencies: [noctalia_ui_codecs_dep, dependency('gio-unix-2.0'), dependency('threads'), dependency('libpulse'), dependency('aubio'), dependency('libpipewire-0.3')])

executable('afloat-native-ipc', 'src/ipc_client.cpp')
