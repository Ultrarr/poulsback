# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT

# A libdrm for the poulsback Gallium driver on Windows (../README.md). Mesa's build enters this
# directory as src/gallium/winsys/poulsback; the two interface directories are in -Dc_args.
inc_pbdrm = include_directories('include')
libpbdrm = static_library('pbdrm', 'pbdrm.c', include_directories : [inc_pbdrm, inc_include],
  dependencies : dep_thread)
dep_pbdrm = declare_dependency(include_directories : [inc_pbdrm, inc_include], link_with : libpbdrm)
# the driver's sources alone see their Linux calls replaced
dep_libdrm = declare_dependency(compile_args : ['-include', 'pbdrm_posix.h'], dependencies : dep_pbdrm)
