; SPDX-License-Identifier: GPL-2.0-or-later
; Independent AIR equivalent of the position-based pattern in mac/check.m.
source_filename = "ryxunx-fragment"
target triple = "air64_v28-apple-macosx26.0.0"

define <4 x float> @ryx_fragment(<4 x float> %position) {
entry:
  %x = extractelement <4 x float> %position, i32 0
  %y = extractelement <4 x float> %position, i32 1
  %ix = fptoui float %x to i32
  %iy = fptoui float %y to i32
  %column = and i32 %ix, 64
  %row = and i32 %iy, 64
  %r = icmp ne i32 %column, 0
  %g = icmp ne i32 %row, 0
  %red = select i1 %r, float 1.0, float 0.0
  %green = select i1 %g, float 1.0, float 0.0
  %v = insertelement <4 x float> <float 0.0, float 0.0, float 1.0, float 1.0>, float %red, i32 0
  %color = insertelement <4 x float> %v, float %green, i32 1
  ret <4 x float> %color
}

!air.fragment = !{!0}
!air.version = !{!5}
!air.language_version = !{!6}
!0 = !{ptr @ryx_fragment, !1, !3}
!1 = !{!2}
!2 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"color"}
!3 = !{!4}
!4 = !{i32 0, !"air.position", !"air.center", !"air.no_perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"position"}
!5 = !{i32 2, i32 8, i32 0}
!6 = !{!"Metal", i32 4, i32 0, i32 0}
