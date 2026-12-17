; SPDX-License-Identifier: GPL-2.0-or-later
; Independent AIR equivalent of the full-screen triangle in mac/check.m.
source_filename = "ryxunx-vertex"
target triple = "air64_v28-apple-macosx26.0.0"

define <4 x float> @ryx_vertex(i32 %i) {
entry:
  %right = icmp eq i32 %i, 1
  %upper = icmp eq i32 %i, 2
  %x = select i1 %right, float 3.0, float -1.0
  %y = select i1 %upper, float 3.0, float -1.0
  %v = insertelement <4 x float> <float 0.0, float 0.0, float 0.0, float 1.0>, float %x, i32 0
  %clip = insertelement <4 x float> %v, float %y, i32 1
  ret <4 x float> %clip
}

!air.vertex = !{!0}
!air.version = !{!5}
!air.language_version = !{!6}
!0 = !{ptr @ryx_vertex, !1, !3}
!1 = !{!2}
!2 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"p"}
!3 = !{!4}
!4 = !{i32 0, !"air.vertex_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"i"}
!5 = !{i32 2, i32 8, i32 0}
!6 = !{!"Metal", i32 4, i32 0, i32 0}
