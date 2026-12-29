# SPDX-License-Identifier: MIT
libsugilitewinsys = static_library(
  'sugilitewinsys',
  files('sugilite_drm_winsys.c'),
  include_directories : [inc_src, inc_include, inc_gallium, inc_gallium_aux, inc_gallium_drivers],
  dependencies : [dep_libdrm, idep_mesautil],
)
