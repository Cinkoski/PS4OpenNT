// PROJECT:     LiberNT host-native tests
// LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
// PURPOSE:     Bonaire ISA reference for the private VS stream-output probe
// COPYRIGHT:   Copyright 2026 LiberNT contributors

s_bfe_u32 s20, s16, 0x70010
v_mbcnt_lo_u32_b32 v1, -1, 0
v_mbcnt_hi_u32_b32 v1, -1, v1
v_cmp_gt_u32_e32 vcc, s20, v1
s_and_saveexec_b64 s[22:23], vcc
s_cbranch_execz skip_store
v_add_i32_e32 v1, vcc, s17, v1
v_add_i32_e32 v1, vcc, s18, v1
v_lshlrev_b32_e32 v1, 2, v1
v_add_i32_e32 v2, vcc, s10, v0
buffer_store_dword v2, v1, s[4:7], 0 offen glc
skip_store:
s_mov_b64 exec, s[22:23]
s_waitcnt vmcnt(0)
v_mov_b32_e32 v3, 0
v_mov_b32_e32 v4, 1.0
exp pos0 v3, v3, v3, v4 done
s_endpgm
