# GNU as's words for valid.h264_ops: the forms of libdragon's rsph264_intra.S and
# rsph264_inter.S (libdragon preview f6807678) that rsp.inc's accessors cannot name.
# vmov's four-operand form with a raw destination field below 8 or source element
# below 8, luv's element field 8-15, and jalr's one-operand form, rd = ra, as those
# files write them, beside forms rsp.inc can name. The lpv, spv and suv lines, the
# `vmov $v01,8, $v02,3` and the vrsq are not theirs: they cover element fields
# 8-15 on the other packed ops, a raw source element other than 0, and the raw
# fields on another single-lane op.
# test_rsp_templates.py assembles it with -march=mips1 -mabi=32 (N64_RSPASFLAGS)
# and -I $N64_INST/mips64-elf/include (where libdragon installs rsp.inc) when libdragon's toolchain is found.
#include <rsp.inc>
#define v_ul_u  $v08
#define v_l0    $v10
#define v_l1    $v11
#define v_l2    $v12
#define v_l3    $v13
#define dcfunc  t9
	.set noreorder
	.text
h264_ops:
	vmov v_ul_u,0, $v00,0
	vmov $v04,4, v_l3,8
	vmov $v04,5, v_l2,8
	vmov $v04,6, v_l1,8
	vmov $v04,7, v_l0,8
	vmov $v02,14, $v02,13
	vmov $v01,8, $v02,3
	vrsq $v03,2, $v04,6
	luv $v01,15, 0,s0
	luv $v02,14, 0,s0
	luv $v03,8, 0,s0
	luv $v00,2, 0*8,s0
	lpv $v05,9, 8,s1
	spv $v06,12, -8,s2
	suv $v07,11, 504,s3
	jalr dcfunc
	nop
	jr ra
	nop
