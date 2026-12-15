x11_opt = get_option('x11')
if host_machine.system() == 'darwin' and x11_opt.auto()
  x11_use = false
else
  x11_use = true
  x11_deps = [
    dependency('x11', required: x11_opt),
    dependency('xi', required: x11_opt),
    dependency('gl', required: x11_opt)
  ]

  foreach dep: x11_deps
    if not dep.found()
      x11_use = false
      break
    endif
  endforeach
endif

if x11_use
  client_src += files('x11.c', 'keytables/evdev.c', 'keytables/at.c')
  client_deps += x11_deps
  config.set10('USE_X11', true)
endif

wayland_opt = get_option('wayland')
if host_machine.system() == 'darwin' and wayland_opt.auto()
  subdir_done()
endif
wayland_deps = [
  dependency('wayland-client', version: '>= 1.18', required: wayland_opt),
  dependency('wayland-cursor', version: '>= 1.18', required: wayland_opt),
  dependency('wayland-egl', version: '>= 9.0.0', required: wayland_opt),
  dependency('wayland-protocols', version: '>= 1.15', required: wayland_opt),
  dependency('libdecor-0', version: '>= 0.1.0', required: wayland_opt),
  dependency('egl', version: '>= 1.5', required: wayland_opt)
]

wayland_protocols = [
  'unstable/pointer-constraints/pointer-constraints-unstable-v1.xml',
  'unstable/primary-selection/primary-selection-unstable-v1.xml',
  'unstable/relative-pointer/relative-pointer-unstable-v1.xml',
]

foreach dep: wayland_deps
  if not dep.found()
    subdir_done()
  endif
endforeach

if not cc.has_header('linux/input-event-codes.h', dependencies: wayland_deps[0], required: wayland_opt)
  subdir_done()
endif

wl_scanner = find_program('wayland-scanner', required: wayland_opt)
if not wl_scanner.found()
  subdir_done()
endif

wl_protocols_dir = wayland_deps[3].get_variable('pkgdatadir')
wl_fs = import('fs')
wl_cursor_shape_xml = wl_protocols_dir / 'staging/cursor-shape/cursor-shape-v1.xml'
wl_tablet_xml = wl_protocols_dir / 'unstable/tablet/tablet-unstable-v2.xml'
if wl_fs.exists(wl_cursor_shape_xml) and wl_fs.exists(wl_tablet_xml)
  wayland_protocols += [
    'unstable/tablet/tablet-unstable-v2.xml',
    'staging/cursor-shape/cursor-shape-v1.xml',
  ]
  config.set10('USE_WAYLAND_CURSOR_SHAPE', true)
endif
wl_fractional_scale_xml = wl_protocols_dir / 'staging/fractional-scale/fractional-scale-v1.xml'
wl_viewporter_xml = wl_protocols_dir / 'stable/viewporter/viewporter.xml'
if wl_fs.exists(wl_fractional_scale_xml) and wl_fs.exists(wl_viewporter_xml)
  wayland_protocols += [
    'staging/fractional-scale/fractional-scale-v1.xml',
    'stable/viewporter/viewporter.xml',
  ]
  config.set10('USE_WAYLAND_FRACTIONAL_SCALE', true)
endif
wl_idle_inhibit_xml = wl_protocols_dir / 'unstable/idle-inhibit/idle-inhibit-unstable-v1.xml'
if wl_fs.exists(wl_idle_inhibit_xml)
  wayland_protocols += ['unstable/idle-inhibit/idle-inhibit-unstable-v1.xml']
  config.set10('USE_WAYLAND_IDLE_INHIBIT', true)
endif
wl_tearing_control_xml = wl_protocols_dir / 'staging/tearing-control/tearing-control-v1.xml'
if wl_fs.exists(wl_tearing_control_xml)
  wayland_protocols += ['staging/tearing-control/tearing-control-v1.xml']
  config.set10('USE_WAYLAND_TEARING_CONTROL', true)
endif
wl_content_type_xml = wl_protocols_dir / 'staging/content-type/content-type-v1.xml'
if wl_fs.exists(wl_content_type_xml)
  wayland_protocols += ['staging/content-type/content-type-v1.xml']
  config.set10('USE_WAYLAND_CONTENT_TYPE', true)
endif
wl_xdg_activation_xml = wl_protocols_dir / 'staging/xdg-activation/xdg-activation-v1.xml'
if wl_fs.exists(wl_xdg_activation_xml)
  wayland_protocols += ['staging/xdg-activation/xdg-activation-v1.xml']
  config.set10('USE_WAYLAND_XDG_ACTIVATION', true)
endif
wl_protocols_source = []
wl_protocols_headers = []

foreach p: wayland_protocols
  xml = wl_protocols_dir / p
  wl_protocols_source += custom_target(xml.underscorify() + '_c',
    input: xml,
    output: '@BASENAME@.c',
    command: [wl_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
  )
  wl_protocols_headers += custom_target(xml.underscorify() + '_h',
    input: xml,
    output: '@BASENAME@.h',
    command: [wl_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
  )
endforeach

wl_protocols_lib = static_library('wl_protocols', wl_protocols_source + wl_protocols_headers, dependencies: wayland_deps[0])
wl_protocols_dep = declare_dependency(link_with: wl_protocols_lib, sources: wl_protocols_headers)

client_src += files('wayland.c', 'keytables/evdev.c')
client_deps += [wayland_deps, wl_protocols_dep]
config.set10('USE_WAYLAND', true)
