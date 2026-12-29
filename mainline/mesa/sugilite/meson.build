# SPDX-License-Identifier: MIT
libsugilite = static_library(
  'sugilite',
  files('sug_bo.c', 'sug_cache.c', 'sug_compile.c', 'sug_draw.c', 'sug_program.c', 'sug_resource.c', 'sug_screen.c', 'sug_state.c'),
  include_directories : [inc_src, inc_include, inc_gallium, inc_gallium_aux, inc_gallium_drivers],
  gnu_symbol_visibility : 'hidden',
  dependencies : [dep_libdrm, idep_nir, idep_mesautil],
)

driver_sugilite = declare_dependency(
  compile_args : '-DGALLIUM_SUGILITE',
  link_with : [libsugilitewinsys, libsugilite],
)

if with_tools.contains('drm-shim')
  shared_library(
    'sugilite_drm_shim',
    ['shim/sugilite_shim.c', 'shim/chip.c'],
    include_directories : [inc_include, inc_src, include_directories('.')],
    dependencies : [dep_drm_shim, idep_mesautil, cc.find_library('m')],
    gnu_symbol_visibility : 'hidden',
  )
endif
