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

# The VA driver over the same calls: the user-mode driver's video decoder (nine_video.c). src/va and
# src/video are copied into src here and include/poulsback into include, and libva's headers are in
# -Dc_args.
inc_pbva = include_directories('src/va', 'src/video')
inc_pbva_driver = include_directories('../../drivers/poulsback', '../../drivers/poulsback/raster',
  '../../drivers/poulsback/compiler')
libpbva = static_library('pbva', 'src/va/va_driver.c', 'src/va/va_drm.c', 'src/va/va_surface.c', 'src/va/va_x11.c',
  'src/va/va_xv_wire.c', 'src/va/va_bob.c', 'src/va/va_bob_ir.c', 'src/va/va_draw.c', 'src/va/va_vpp.c',
  'src/va/codec_mpeg2.c', 'src/va/codec_h264.c', 'src/va/codec_mpeg4.c', 'src/va/codec_vc1.c',
  'src/video/msvdx_proto.c', 'src/video/msvdx_cmd.c', 'src/video/msvdx_vlc.c', 'src/video/msvdx_vlc_mpeg4.c',
  'src/video/msvdx_vlc_vc1.c', 'src/video/msvdx_vlc_vc1_codes.c',
  include_directories : [inc_pbva, inc_pbva_driver], dependencies : [dep_libdrm, dep_thread],
  build_by_default : false)
