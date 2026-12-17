; SPDX-License-Identifier: GPL-2.0-or-later
; Hand-authored AIR test input for the Metal translation path. The test
; launches an exact multiple of 64 lanes, each owning a single uint.
source_filename = "ryxunx-words"
target triple = "air64_v28-apple-macosx26.0.0"

define void @ryx_words(ptr addrspace(1) noalias readonly %a, ptr addrspace(1) noalias readonly %b, ptr addrspace(1) noalias writeonly %c, i32 %tid) {
entry:
  %i = zext i32 %tid to i64
  %ap = getelementptr inbounds i32, ptr addrspace(1) %a, i64 %i
  %bp = getelementptr inbounds i32, ptr addrspace(1) %b, i64 %i
  %cp = getelementptr inbounds i32, ptr addrspace(1) %c, i64 %i
  %left = load i32, ptr addrspace(1) %ap, align 4
  %right = load i32, ptr addrspace(1) %bp, align 4
  %salt = mul i32 %tid, 37
  %m = xor i32 %left, %salt
  %answer = add i32 %m, %right
  store i32 %answer, ptr addrspace(1) %cp, align 4
  ret void
}

!air.kernel = !{!0}
!air.version = !{!7}
!air.language_version = !{!8}
!0 = !{ptr @ryx_words, !1, !2}
!1 = !{}
!2 = !{!3, !4, !5, !6}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"a"}
!4 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"b"}
!5 = !{i32 2, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"c"}
!6 = !{i32 3, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"tid"}
!7 = !{i32 2, i32 8, i32 0}
!8 = !{!"Metal", i32 4, i32 0, i32 0}
