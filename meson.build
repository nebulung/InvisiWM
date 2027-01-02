# SPDX-License-Identifier: GPL-2.0-or-later
project('visiwm', 'c',
  version: '0.1.0',
  meson_version: '>=1.0',
  default_options: ['c_std=c11', 'buildtype=debugoptimized', 'warning_level=2', 'werror=true',
    'b_pie=true'],
)

add_project_arguments('-DWLR_USE_UNSTABLE', '-Wno-unused-parameter',
  language: 'c')

# Hardening, docs/feature-plan.md §19. warning_level=2 gives -Wall -Wextra and
# werror=true makes them errors; b_pie=true builds a PIE.
cc = meson.get_compiler('c')
add_project_arguments(cc.get_supported_arguments(
  '-fstack-protector-strong', '-fcf-protection'), language: 'c')
# glibc's fortify needs optimization, and gets in the sanitizers' way.
if get_option('optimization') not in ['0'] and get_option('b_sanitize') == 'none'
  add_project_arguments('-U_FORTIFY_SOURCE', '-D_FORTIFY_SOURCE=3',
    language: 'c')
endif
add_project_link_arguments(cc.get_supported_link_arguments(
  '-Wl,-z,relro', '-Wl,-z,now'), language: 'c')
# libFuzzer fuzz targets (-Dfuzz=libfuzzer, clang): every file is built for
# coverage, so the fuzzer sees inside the parsers it calls.
if get_option('fuzz') == 'libfuzzer'
  add_project_arguments('-fsanitize=fuzzer-no-link', language: 'c')
endif

# Where themes are found besides ~/.config/visiwm/themes: this source tree,
# so a build runs without installing, then the installed copy.
theme_dir = get_option('prefix') / get_option('datadir') / 'visiwm/themes'
add_project_arguments(
  '-DVISIWM_SOURCE_THEMES="@0@"'.format(meson.project_source_root() / 'themes'),
  '-DVISIWM_INSTALLED_THEMES="@0@"'.format(theme_dir),
  language: 'c')
# The art's sources and the script that makes it stay in the tree.
install_subdir('themes/hull-plating', install_dir: theme_dir,
  exclude_directories: ['source', 'gtk'], exclude_files: ['make-art.py', 'preview.png'])
install_subdir('themes/hull-plating/gtk/Hull-Plating',
  install_dir: get_option('prefix') / get_option('datadir') / 'themes')
install_subdir('themes/gunmetal', install_dir: theme_dir,
  exclude_directories: ['gtk'], exclude_files: ['make-art.py', 'preview.png'])
install_subdir('themes/gunmetal/gtk/Gunmetal',
  install_dir: get_option('prefix') / get_option('datadir') / 'themes')
install_subdir('themes/invisigoth', install_dir: theme_dir,
  exclude_directories: ['gtk'], exclude_files: ['make-art.py', 'preview.png'])
install_subdir('themes/invisigoth/gtk/Invisigoth',
  install_dir: get_option('prefix') / get_option('datadir') / 'themes')
install_subdir('themes/augment-bay', install_dir: theme_dir,
  exclude_directories: ['gtk'], exclude_files: ['make-art.py', 'preview.png'])
install_subdir('themes/augment-bay/gtk/Augment-Bay',
  install_dir: get_option('prefix') / get_option('datadir') / 'themes')
install_subdir('themes/hi-fi', install_dir: theme_dir,
  exclude_directories: ['gtk'], exclude_files: ['make-art.py', 'preview.png'])
install_subdir('themes/hi-fi/gtk/Hi-Fi',
  install_dir: get_option('prefix') / get_option('datadir') / 'themes')
install_subdir('themes/orbital', install_dir: theme_dir,
  exclude_directories: ['source', 'gtk'], exclude_files: ['make-art.py', 'preview.png'])
install_subdir('themes/orbital/gtk/Orbital',
  install_dir: get_option('prefix') / get_option('datadir') / 'themes')
install_subdir('themes/bulkhead', install_dir: theme_dir,
  exclude_directories: ['gtk'], exclude_files: ['make-art.py', 'preview.png'])
install_subdir('themes/bulkhead/gtk/Bulkhead',
  install_dir: get_option('prefix') / get_option('datadir') / 'themes')
install_subdir('themes/bayou', install_dir: theme_dir,
  exclude_directories: ['gtk'], exclude_files: ['make-art.py', 'preview.png'])
install_subdir('themes/bayou/gtk/Bayou',
  install_dir: get_option('prefix') / get_option('datadir') / 'themes')
install_subdir('themes/invisigoth-noir', install_dir: theme_dir,
  exclude_directories: ['gtk'], exclude_files: ['make-art.py', 'preview.png'])
install_subdir('themes/invisigoth-noir/gtk/Invisigoth-Noir',
  install_dir: get_option('prefix') / get_option('datadir') / 'themes')
install_subdir('themes/imperial-amber', install_dir: theme_dir,
  exclude_directories: ['source', 'gtk'], exclude_files: ['make-art.py', 'preview.png'])
# Its GTK theme goes where GTK looks for them.
install_subdir('themes/imperial-amber/gtk/Imperial-Amber',
  install_dir: get_option('prefix') / get_option('datadir') / 'themes')
install_subdir('themes/diehard4', install_dir: theme_dir,
  exclude_directories: ['gtk'], exclude_files: ['make-art.py', 'preview.png'])
install_subdir('themes/diehard4/gtk/DieHard4',
  install_dir: get_option('prefix') / get_option('datadir') / 'themes')

# The system settings file, read before the user's own.
config_dir = get_option('prefix') / get_option('datadir') / 'visiwm'
add_project_arguments(
  '-DVISIWM_SOURCE_CONFIG="@0@"'.format(
    meson.project_source_root() / 'config/visiwm.conf'),
  '-DVISIWM_INSTALLED_CONFIG="@0@"'.format(config_dir / 'visiwm.conf'),
  '-DVISIWM_SOURCE_QUIRKS="@0@"'.format(
    meson.project_source_root() / 'config/quirks.conf'),
  '-DVISIWM_INSTALLED_QUIRKS="@0@"'.format(config_dir / 'quirks.conf'),
  '-DVISIWM_SOURCE_MENU="@0@"'.format(
    meson.project_source_root() / 'config/menu.conf'),
  '-DVISIWM_INSTALLED_MENU="@0@"'.format(config_dir / 'menu.conf'),
  language: 'c')
install_data('config/visiwm.conf', 'config/quirks.conf', 'config/menu.conf',
  install_dir: config_dir)

# Running as a login session: the display manager's entry, the start
# script, and which portal backends to use.
session_conf = configuration_data()
session_conf.set('BINDIR', get_option('prefix') / get_option('bindir'))
configure_file(input: 'session/start-visiwm.in', output: 'start-visiwm',
  configuration: session_conf, install: true,
  install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')
configure_file(input: 'session/visiwm.desktop.in',
  output: 'visiwm.desktop', configuration: session_conf, install: true,
  install_dir: get_option('datadir') / 'wayland-sessions')
install_data('session/visiwm-lock', install_dir: get_option('bindir'),
  install_mode: 'rwxr-xr-x')
install_data('session/visiwm-portals.conf',
  install_dir: get_option('datadir') / 'xdg-desktop-portal')

wlroots = dependency('wlroots-0.19')
wayland_server = dependency('wayland-server')
xkbcommon = dependency('xkbcommon')
wayland_protocols = dependency('wayland-protocols')
cairo = dependency('cairo')
pangocairo = dependency('pangocairo')
gio = dependency('gio-2.0')
libdrm = dependency('libdrm')
pixman = dependency('pixman-1')
xcb = dependency('xcb')
# JPEG wallpapers, when libjpeg is there; PNG works either way.
jpeg = dependency('libjpeg', required: get_option('jpeg'))
if jpeg.found()
  add_project_arguments('-DHAVE_JPEG', language: 'c')
endif
# SVG icons in the start menu, when librsvg is there; PNG works either way.
rsvg = dependency('librsvg-2.0', version: '>=2.46', required: get_option('svg'))
m = meson.get_compiler('c').find_library('m')

wayland_scanner = find_program(
  dependency('wayland-scanner', native: true).get_variable('wayland_scanner'),
  native: true,
)
wl_protocol_dir = wayland_protocols.get_variable('pkgdatadir')

xdg_shell_header = custom_target('xdg-shell-protocol.h',
  input: wl_protocol_dir / 'stable/xdg-shell/xdg-shell.xml',
  output: 'xdg-shell-protocol.h',
  command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
)

output_power_header = custom_target('wlr-output-power-management-unstable-v1-protocol.h',
  input: 'protocols/wlr-output-power-management-unstable-v1.xml',
  output: 'wlr-output-power-management-unstable-v1-protocol.h',
  command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
)

layer_shell_header = custom_target('wlr-layer-shell-unstable-v1-protocol.h',
  input: 'protocols/wlr-layer-shell-unstable-v1.xml',
  output: 'wlr-layer-shell-unstable-v1-protocol.h',
  command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
)

glass_header = custom_target('visiwm-glass-v1-protocol.h',
  input: 'protocols/visiwm-glass-v1.xml',
  output: 'visiwm-glass-v1-protocol.h',
  command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
)

# wlroots brings the code of the protocols it speaks; this one is ours.
glass_code = custom_target('visiwm-glass-v1-protocol.c',
  input: 'protocols/visiwm-glass-v1.xml',
  output: 'visiwm-glass-v1-protocol.c',
  command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

pointer_constraints_header = custom_target('pointer-constraints-unstable-v1-protocol.h',
  input: wl_protocol_dir / 'unstable/pointer-constraints/pointer-constraints-unstable-v1.xml',
  output: 'pointer-constraints-unstable-v1-protocol.h',
  command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
)

conf_lib = static_library('conf', 'src/conf.c')
theme_lib = static_library('theme', ['src/theme.c', 'src/png.c', 'src/image.c'],
  dependencies: [cairo, m, jpeg], link_with: conf_lib)
# Pictures read by a separate program, visiwm-decode (src/decode.h).
installed_decode = get_option('prefix') / get_option('libexecdir') / 'visiwm-decode'
# Finds windows' icons for Alt-Tab, the same way.
installed_icon = get_option('prefix') / get_option('libexecdir') / 'visiwm-icon'
decode_lib = static_library('decode', 'src/decode.c',
  c_args: ['-DVISIWM_INSTALLED_DECODE="@0@"'.format(installed_decode),
    '-DVISIWM_INSTALLED_ICON="@0@"'.format(installed_icon)],
  dependencies: cairo, link_with: theme_lib)
visiwm_decode = executable('visiwm-decode', 'tools/visiwm-decode.c',
  dependencies: cairo, link_with: theme_lib, install: true,
  install_dir: get_option('libexecdir'))
# The script that hands a theme's GTK theme to GTK apps (src/gtk_theme.h).
installed_gtk_theme = get_option('prefix') / get_option('libexecdir') / 'visiwm-gtk-theme'
configure_file(input: 'tools/visiwm-gtk-theme', output: 'visiwm-gtk-theme',
  copy: true, install: true, install_dir: get_option('libexecdir'),
  install_mode: 'rwxr-xr-x')
# Writes screenshots (src/screenshot.h).
installed_shot = get_option('prefix') / get_option('libexecdir') / 'visiwm-shot'
visiwm_shot = executable('visiwm-shot', 'tools/visiwm-shot.c',
  dependencies: [cairo, gio], install: true,
  install_dir: get_option('libexecdir'))
parts_lib = static_library('parts', 'src/parts.c', dependencies: cairo)
# The start menu's icons, a part of the bar.
icons_lib = static_library('icons', 'bar/icons.c',
  include_directories: include_directories('src'),
  c_args: rsvg.found() ? ['-DHAVE_RSVG'] : [], dependencies: [cairo, rsvg],
  link_with: theme_lib)
# The installed apps, for the systembar's start menu.
apps_lib = static_library('apps', 'src/apps.c')
visiwm_icon = executable('visiwm-icon', 'tools/visiwm-icon.c',
  include_directories: include_directories('src'), dependencies: cairo,
  link_with: [icons_lib, apps_lib], install: true,
  install_dir: get_option('libexecdir'))
threads = dependency('threads')
# Folders read in a thread, for the wallpaper browser.
listing_lib = static_library('listing', 'src/listing.c',
  dependencies: [pangocairo, threads])
action_lib = static_library('action', ['src/action.c', 'src/monitor_conf.c',
    'src/dropdown_conf.c'], dependencies: m)
ctl_request_lib = static_library('ctl_request', 'src/ctl_request.c')
menu_lib = static_library('menu', 'src/menu.c', link_with: [conf_lib, action_lib])
settings_lib = static_library('settings', ['src/settings.c', 'src/rules.c', 'src/place.c', 'src/snap.c',
    'src/remember.c',
    'src/wallpaper_conf.c', 'src/choices.c'],
  dependencies: [xkbcommon, cairo], link_with: [conf_lib, action_lib])

visiwm = executable('visiwm',
  ['src/visiwm.c', 'src/windows.c', 'src/cycle.c', 'src/outline.c', 'src/screenshot.c', 'src/app_icons.c', 'src/workspace.c', 'src/run.c', 'src/keyboard.c',
   'src/input.c', 'src/output.c', 'src/xdg.c', 'src/frame.c', 'src/shadow.c', 'src/ctl.c', 'src/cairo_buffer.c', 'src/shm_allocator.c',
   'src/popup.c', 'src/dropdown.c', 'src/overview.c', 'src/overview_layout.c', 'src/thumb.c', 'src/draw.c', 'src/menu_ui.c', 'src/dialog.c', 'src/browser.c', 'src/layer.c', 'src/foreign.c', 'src/lock.c', 'src/xwayland.c', 'src/pointer.c', 'src/wallpaper.c', 'src/blur.c', 'src/blur_math.c', 'src/gtk_theme.c', 'src/terminal.c', xdg_shell_header, layer_shell_header,
   output_power_header, pointer_constraints_header, glass_header, glass_code],
  dependencies: [wlroots, wayland_server, xkbcommon, cairo, pangocairo, libdrm, pixman, xcb,
    m],
  link_with: [conf_lib, action_lib, settings_lib, theme_lib, decode_lib, parts_lib, menu_lib, ctl_request_lib, listing_lib],
  c_args: ['-DVISIWM_INSTALLED_GTK_THEME="@0@"'.format(installed_gtk_theme),
    '-DVISIWM_INSTALLED_SHOT="@0@"'.format(installed_shot)],
  install: true,
)

visiwm_ctl = executable('visiwm-ctl', 'tools/visiwm-ctl.c', install: true)

test('conf', executable('test_conf', 'tests/test_conf.c', link_with: conf_lib),
  args: [meson.project_source_root() / 'config/visiwm.conf',
         meson.project_source_root() / 'tests/themes/smoke/theme.conf'],
)

test('theme', executable('test_theme', 'tests/test_theme.c',
    dependencies: [cairo], link_with: [theme_lib, conf_lib]),
  args: [meson.project_source_root() / 'tests/themes/smoke'],
)

test('parts', executable('test_parts', 'tests/test_parts.c',
    dependencies: [cairo], link_with: [parts_lib, theme_lib, conf_lib]),
  args: [meson.project_source_root() / 'tests/themes/smoke'],
)

test('action', executable('test_action', 'tests/test_action.c',
  link_with: action_lib))

test('settings', executable('test_settings', 'tests/test_settings.c',
    dependencies: [xkbcommon, cairo], link_with: [settings_lib, action_lib, conf_lib]),
  args: [meson.project_source_root() / 'config/visiwm.conf'],
)

test('menu', executable('test_menu', 'tests/test_menu.c',
    link_with: [menu_lib, action_lib, conf_lib]),
  args: [meson.project_source_root() / 'config/menu.conf'],
)

test('apps', executable('test_apps', 'tests/test_apps.c',
    link_with: apps_lib),
  args: [meson.current_build_dir()])

test('start-menu', executable('test_start_menu',
    ['tests/test_start_menu.c', 'bar/start_menu.c', 'bar/app_ids.c',
      'src/draw.c'],
    include_directories: include_directories('src'),
    dependencies: [cairo, pangocairo, m],
    link_with: [apps_lib, theme_lib, parts_lib, conf_lib]))

test('listing', executable('test_listing', 'tests/test_listing.c',
    dependencies: threads, link_with: listing_lib),
  args: [meson.current_build_dir()])

test('app-ids', executable('test_app_ids',
    ['tests/test_app_ids.c', 'bar/app_ids.c']),
  args: [meson.current_build_dir()])

test('bar-panel', executable('test_bar_panel',
    ['tests/test_bar_panel.c', 'bar/bar_panel.c', 'src/draw.c'],
    include_directories: include_directories('src'),
    dependencies: [cairo, pangocairo, m],
    link_with: [theme_lib, parts_lib, conf_lib]))

test('calendar', executable('test_calendar',
    ['tests/test_calendar.c', 'bar/calendar.c', 'src/draw.c'],
    include_directories: include_directories('src'),
    dependencies: [cairo, pangocairo, m],
    link_with: [theme_lib, parts_lib, conf_lib]))

test('tray', executable('test_tray',
    ['tests/test_tray.c', 'bar/tray.c', 'bar/status.c'],
    include_directories: include_directories('src'),
    dependencies: [cairo, gio, m],
    link_with: icons_lib))

test('status_panel', executable('test_status_panel',
    ['tests/test_status_panel.c', 'bar/status_panel.c', 'src/draw.c'],
    include_directories: include_directories('src'),
    dependencies: [cairo, pangocairo, m],
    link_with: [theme_lib, parts_lib, conf_lib]))

test('notify', executable('test_notify',
    ['tests/test_notify.c', 'bar/notify.c', 'bar/notify_view.c',
      'src/draw.c'],
    include_directories: include_directories('src'),
    dependencies: [cairo, pangocairo, gio, m],
    link_with: [theme_lib, parts_lib, conf_lib]))

test('network', executable('test_network',
    ['tests/test_network.c', 'bar/network.c'],
    dependencies: gio))

test('media', executable('test_media',
    ['tests/test_media.c', 'bar/media.c'], dependencies: gio))

test('icons', executable('test_icons', 'tests/test_icons.c',
    dependencies: cairo, link_with: icons_lib,
    c_args: rsvg.found() ? ['-DHAVE_RSVG'] : []),
  args: [meson.current_build_dir()])

test('image', executable('test_image', 'tests/test_image.c',
    dependencies: [cairo, jpeg], link_with: theme_lib),
  args: [meson.current_build_dir()])

# Against a helper that misbehaves on purpose, then the real one.
test_decode_helper = executable('test_decode_helper',
  'tests/decode_helper.c', dependencies: cairo)
test('decode', executable('test_decode', 'tests/test_decode.c',
    dependencies: cairo, link_with: decode_lib),
  args: [meson.current_build_dir(), test_decode_helper, visiwm_decode,
    visiwm_icon])

test('blur', executable('test_blur', ['tests/test_blur.c', 'src/blur_math.c'],
  dependencies: pixman))
test('monitors', executable('test_monitors', 'tests/test_monitors.c',
  link_with: [action_lib, conf_lib]))
test('dropdowns', executable('test_dropdowns', 'tests/test_dropdowns.c',
  link_with: [action_lib, conf_lib]))
test('overview', executable('test_overview',
  ['tests/test_overview.c', 'src/overview_layout.c'], dependencies: m))
test('place', executable('test_place', ['tests/test_place.c', 'src/place.c']))
test('remember', executable('test_remember',
    ['tests/test_remember.c', 'src/remember.c']),
  args: [meson.current_build_dir()])
test('ctl', executable('test_ctl', ['tests/test_ctl.c', 'src/ctl.c'],
  dependencies: [wlroots, wayland_server], link_with: ctl_request_lib))
test('snap', executable('test_snap', ['tests/test_snap.c', 'src/snap.c']))
test('rules', executable('test_rules', ['tests/test_rules.c', 'src/rules.c', 'src/place.c'],
  link_with: conf_lib))

# Client code for the protocols that the test client and the bar speak.
client_protocols = {}
foreach name, xml : {
  'xdg-shell': wl_protocol_dir / 'stable/xdg-shell/xdg-shell.xml',
  'xdg-decoration': wl_protocol_dir / 'unstable/xdg-decoration/xdg-decoration-unstable-v1.xml',
  'primary-selection': wl_protocol_dir / 'unstable/primary-selection/primary-selection-unstable-v1.xml',
  'keyboard-shortcuts-inhibit': wl_protocol_dir / 'unstable/keyboard-shortcuts-inhibit/keyboard-shortcuts-inhibit-unstable-v1.xml',
  'ext-session-lock': wl_protocol_dir / 'staging/ext-session-lock/ext-session-lock-v1.xml',
  'idle-inhibit': wl_protocol_dir / 'unstable/idle-inhibit/idle-inhibit-unstable-v1.xml',
  'pointer-constraints': wl_protocol_dir / 'unstable/pointer-constraints/pointer-constraints-unstable-v1.xml',
  'xdg-activation': wl_protocol_dir / 'staging/xdg-activation/xdg-activation-v1.xml',
  'wlr-layer-shell': 'protocols/wlr-layer-shell-unstable-v1.xml',
  'wlr-foreign-toplevel': 'protocols/wlr-foreign-toplevel-management-unstable-v1.xml',
  'wlr-output-management': 'protocols/wlr-output-management-unstable-v1.xml',
  'visiwm-glass': 'protocols/visiwm-glass-v1.xml',
}
  client_protocols += {name: [
    custom_target(name + '-client-protocol.h', input: xml,
      output: name + '-client-protocol.h',
      command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@']),
    custom_target(name + '-client-protocol.c', input: xml,
      output: name + '-client-protocol.c',
      command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@']),
  ]}
endforeach

# The systembar: a separate program, so a crash in it can't take the window
# manager down. Its settings file is read like the window manager's.
bar_src = ['bar/visiwm-bar.c', 'bar/start_menu.c', 'bar/bar_panel.c',
  'bar/calendar.c', 'bar/app_ids.c',
  'bar/tray.c', 'bar/status.c', 'bar/status_panel.c', 'bar/status_view.c',
  'bar/network.c', 'bar/media.c', 'bar/notify.c', 'bar/notify_view.c', 'src/draw.c',
  'src/blur_math.c']
foreach name : ['wlr-layer-shell', 'wlr-foreign-toplevel', 'xdg-shell',
    'visiwm-glass', 'xdg-activation']
  bar_src += client_protocols[name]
endforeach
visiwm_bar = executable('visiwm-bar', bar_src,
  include_directories: include_directories('src'),
  c_args: [
    '-DVISIWM_SOURCE_BAR="@0@"'.format(meson.project_source_root() / 'config/bar.conf'),
    '-DVISIWM_INSTALLED_BAR="@0@"'.format(config_dir / 'bar.conf'),
    '-Wno-missing-field-initializers'],
  dependencies: [dependency('wayland-client'), dependency('wayland-cursor'),
    cairo, pangocairo, pixman, xkbcommon, m, gio],
  link_with: [theme_lib, parts_lib, conf_lib, apps_lib, icons_lib],
  install: true,
)
install_data('config/bar.conf', install_dir: config_dir)

# A scripted Wayland client for the scripts in tests/wm. See tests/wm/README.md.
test_client_src = ['tests/wm/client.c']
foreach name, files : client_protocols
  test_client_src += files
endforeach
test_xclient = executable('test_xclient', 'tests/wm/xclient.c',
  dependencies: dependency('xcb'))
test_client = executable('test_client', test_client_src,
  c_args: ['-Wno-missing-field-initializers', '-Wno-misleading-indentation'],
  dependencies: [dependency('wayland-client'), xkbcommon])

# The window manager itself, without a display. One Meson test for each test in
# the script, so they run side by side. See tests/wm/README.md.
python3 = import('python').find_installation('python3')
test_wm = files('tests/wm/test_wm.py')
foreach name : run_command(python3, test_wm, '--list',
    check: true).stdout().split()
  test('wm ' + name, python3,
    args: [test_wm, meson.current_build_dir(), name],
    depends: [visiwm, visiwm_decode, visiwm_icon, visiwm_shot, visiwm_ctl, visiwm_bar, test_client, test_xclient],
    suite: 'wm')
endforeach

# Stands in for a login session, so vt.sh can test Ctrl+Alt+F1 to F12 nested.
shared_library('vt_shim', 'tests/wm/vt-shim.c',
  dependencies: wlroots.partial_dependency(compile_args: true, includes: true))

# Fuzzing the parsers (§19): config, actions, control requests, settings, menus and pipe
# menus, themes, pictures, apps' .desktop files, icon themes. The seeds are the real
# files, plus a few of fuzz/corpus. With -Dfuzz=libfuzzer (clang) each is a libFuzzer program:
# build/fuzz_conf -max_total_time=60 fuzz/corpus/... config/...
src = meson.project_source_root()
fuzz_libfuzzer = get_option('fuzz') == 'libfuzzer'
fuzz_targets = {
  'conf': [[conf_lib], [], [src / 'config/visiwm.conf',
    src / 'config/menu.conf', src / 'config/quirks.conf',
    src / 'fuzz/corpus/conf']],
  'action': [[action_lib], [], [src / 'fuzz/corpus/action']],
  'ctl': [[ctl_request_lib], [], [src / 'fuzz/corpus/ctl']],
  'settings': [[settings_lib, action_lib, conf_lib], [xkbcommon, cairo],
    [src / 'config/visiwm.conf', src / 'config/quirks.conf']],
  'menu': [[menu_lib, action_lib, conf_lib], [], [src / 'config/menu.conf',
    src / 'fuzz/corpus/menu']],
  'theme': [[theme_lib, conf_lib], [cairo], [src / 'tests/themes/smoke/theme.conf',
    src / 'themes/imperial-amber/theme.conf',
    src / 'themes/diehard4/theme.conf',
    src / 'themes/hull-plating/theme.conf',
    src / 'themes/gunmetal/theme.conf',
    src / 'themes/invisigoth/theme.conf',
    src / 'themes/augment-bay/theme.conf',
    src / 'themes/hi-fi/theme.conf',
    src / 'themes/orbital/theme.conf',
    src / 'themes/bulkhead/theme.conf',
    src / 'themes/bayou/theme.conf',
    src / 'themes/invisigoth-noir/theme.conf', src / 'fuzz/corpus/theme']],
  'apps': [[apps_lib], [], [src / 'fuzz/corpus/apps']],
  'icons': [[icons_lib], [cairo], [src / 'fuzz/corpus/icons']],
  'image': [[theme_lib], [cairo, jpeg], [src / 'fuzz/corpus/image']],
}
foreach name, t : fuzz_targets
  exe = executable('fuzz_' + name,
    ['fuzz/fuzz_' + name + '.c'] + (fuzz_libfuzzer ? [] : ['fuzz/driver.c']),
    link_with: t[0], dependencies: t[1],
    c_args: fuzz_libfuzzer ? ['-fsanitize=fuzzer'] : [],
    link_args: fuzz_libfuzzer ? ['-fsanitize=fuzzer'] : [])
  test('fuzz-' + name, exe,
    args: (fuzz_libfuzzer ? ['-runs=0'] : []) + t[2], suite: 'fuzz')
endforeach
