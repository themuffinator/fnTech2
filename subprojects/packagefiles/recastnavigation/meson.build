project('recastnavigation', 'cpp',
  version: '1.6.0',
  license: 'Zlib',
  default_options: [
    'cpp_std=c++17',
    'default_library=static',
    'werror=false',
  ],
)

recast_src = [
  'Recast/Source/Recast.cpp',
  'Recast/Source/RecastAlloc.cpp',
  'Recast/Source/RecastArea.cpp',
  'Recast/Source/RecastAssert.cpp',
  'Recast/Source/RecastContour.cpp',
  'Recast/Source/RecastFilter.cpp',
  'Recast/Source/RecastLayers.cpp',
  'Recast/Source/RecastMesh.cpp',
  'Recast/Source/RecastMeshDetail.cpp',
  'Recast/Source/RecastRasterization.cpp',
  'Recast/Source/RecastRegion.cpp',
]

detour_src = [
  'Detour/Source/DetourAlloc.cpp',
  'Detour/Source/DetourAssert.cpp',
  'Detour/Source/DetourCommon.cpp',
  'Detour/Source/DetourNavMesh.cpp',
  'Detour/Source/DetourNavMeshBuilder.cpp',
  'Detour/Source/DetourNavMeshQuery.cpp',
  'Detour/Source/DetourNode.cpp',
]

recast_inc = include_directories('Recast/Include', 'Detour/Include')

cpp = meson.get_compiler('cpp')
recast_cpp_args = []
if cpp.get_id() == 'msvc'
  recast_cpp_args += ['/wd4244', '/wd4267', '/wd4305', '/wd4018', '/D_CRT_SECURE_NO_WARNINGS']
else
  recast_cpp_args += cpp.get_supported_arguments([
    '-Wno-unused-parameter',
    '-Wno-sign-compare',
    '-Wno-missing-field-initializers',
    '-fno-exceptions',
    '-fno-rtti',
  ])
endif

recastnavigation_lib = static_library('recastnavigation',
  recast_src + detour_src,
  include_directories: recast_inc,
  cpp_args: recast_cpp_args,
  install: false,
)

recastnavigation_dep = declare_dependency(
  link_with: recastnavigation_lib,
  include_directories: recast_inc,
)
