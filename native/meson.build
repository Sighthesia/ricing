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
screencopy = []
foreach mode, suffix : {'client-header':'h', 'private-code':'c'}
  screencopy += custom_target('wlr-screencopy-' + mode,
    input: 'wlr-screencopy-unstable-v1.xml', output: 'wlr-screencopy-client-protocol.' + suffix,
    command: [scanner, mode, '@INPUT@', '@OUTPUT@'])
endforeach
session_lock = []
foreach mode, suffix : {'client-header':'h', 'private-code':'c'}
  session_lock += custom_target('ext-session-lock-' + mode,
    input: 'ext-session-lock-v1.xml', output: 'ext-session-lock-client-protocol.' + suffix,
    command: [scanner, mode, '@INPUT@', '@OUTPUT@'])
endforeach
wp_dir = dependency('wayland-protocols').get_variable('pkgdatadir')
toplevel_capture_protos = []
foreach proto, proto_path : {
  'ext-foreign-toplevel-list-v1': wp_dir / 'staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml',
  'ext-image-capture-source-v1': wp_dir / 'staging/ext-image-capture-source/ext-image-capture-source-v1.xml',
  'ext-image-copy-capture-v1': wp_dir / 'staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml',
}
  foreach mode, suffix : {'client-header':'h', 'private-code':'c'}
    toplevel_capture_protos += custom_target(proto + '-' + mode,
      input: proto_path, output: proto + '-client-protocol.' + suffix,
      command: [scanner, mode, '@INPUT@', '@OUTPUT@'])
  endforeach
endforeach
cpp = meson.get_compiler('cpp')
pam = cpp.find_library('pam', required: true)
categories = custom_target('application-categories',
  input: 'afloat/services/launcher/LauncherCategories.js', output: ['categories.inc', 'clipboard.inc'],
  command: [find_program('python3'), files('src/categories.py'), '@INPUT@', '@OUTPUT@'])

executable('afloat-native', 'src/main.cpp', 'src/audio.cpp', 'src/tray.cpp', 'src/controls.cpp', 'src/osd.cpp', 'src/toplevel_capture.cpp', 'src/window_switcher.cpp', 'src/window_hint_service.cpp', 'src/window_hint_view.cpp', 'src/sidebar_shell.cpp', 'src/right_sidebar.cpp', 'src/right_sidebar_pages.cpp', 'src/left_sidebar.cpp', 'src/settings_page.cpp', 'src/wallpaper_page.cpp', 'src/wallpaper_catalog.cpp', 'src/system_control.cpp', 'src/system_page.cpp', 'src/file_picker.cpp', 'src/calendar_store.cpp', 'src/devices.cpp',
  'noctalia/lib/system/icon_resolver.cpp', 'noctalia/lib/system/freedesktop_key_file.cpp',
  'src/niri.cpp', 'src/bar.cpp', 'src/bar_state.cpp', 'src/screen_corners.cpp', 'src/config_snapshot.cpp', 'src/config_store.cpp', 'src/config_lease.cpp', 'src/widget_settings.cpp', 'src/layout_edit.cpp', 'src/apps.cpp', 'src/launch_history.cpp', 'src/panel.cpp', 'src/preferences.cpp', 'src/standalone_prefs.cpp', 'src/appearance_sources.cpp',
  'src/notices.cpp', 'src/cards.cpp', 'src/ripple.cpp', 'src/media.cpp', 'src/lyrics.cpp', 'src/sources.cpp', 'src/spectrum.cpp', 'src/wallpaper.cpp', 'src/palette.cpp', 'src/theme_schedule.cpp', 'src/app_theme.cpp', 'src/clock_placement.cpp', 'src/session_actions.cpp',
  'src/screencopy.cpp', 'src/region_detect.cpp', 'src/screenshot_annotate.cpp', 'src/ocr_service.cpp', 'src/screenshot_overlay.cpp', 'src/screenshot_service.cpp',
  categories, layer, screencopy, toplevel_capture_protos,
  dependencies: [noctalia_ui_codecs_dep, dependency('gio-unix-2.0'), dependency('threads'), dependency('libpulse'), dependency('aubio'), dependency('libpipewire-0.3')])

executable('afloat-native-lock', 'src/lock_daemon_main.cpp', 'src/lock.cpp', 'src/niri.cpp', 'src/clock_placement.cpp',
  'src/session_actions.cpp', 'src/palette.cpp', 'src/theme_schedule.cpp', 'src/config_snapshot.cpp', 'src/widget_settings.cpp', 'src/bar_state.cpp',
  layer, session_lock,
  dependencies: [noctalia_ui_codecs_dep, dependency('gio-unix-2.0'), dependency('threads')])

executable('afloat-native-pam', 'src/pam_helper_main.cpp',
  dependencies: [dependency('threads'), pam])

executable('afloat-native-ipc', 'src/ipc_client.cpp')
