# aw-nr pass utama: daftar cek C1-C6 (dari awcap1/awcap2, title scene, 2080 draws / 87 resolves)

Regenerate: `python3 -I tools/awnr_passes.py logs/nr4cap/awcap1.txt` (awcap2 identical pass structure).

## C1/C2 Timeline (EDRAM @0 color, @0x668 depth, pitch 960 x1 unless noted)
| Seg | Passes | What | Depends on old EDRAM | Output |
|---|---|---|---|---|
| S  | 7-24  | 5 shadow maps, pitch 1040, D24FS8 @0. "color" sub-passes have mask=0 (really depth-only) | clear (22, 520x4) | Z resolves 19350000 18790000 18770000 187B0000 19980000 |
| A  | 25-28 | clear Z (25, 480x4) -> 3 depth draws (26) -> clear C (27, 480x4) -> G-buffer 405 draws fp16 | only own clears | 1C610000 (Z), 1C214000 |
| B  | 29-61 | linear depth 32f (29,30), stencil volumes + lights 8888 (31-45, blend 07060706), light accum 16x4 additive (46-61) | Z@668 from A (z test, no write) | 1F0F1000 1F0AD000 1C81C000(v1) 1C016000 1BC1A000 1CFB0000 |
| C  | 62-68 | **clear Z (62) -> 63 -> 64 7e3 -> z-prepass 117 (65) -> HDR 560 (66) -> 7e3as16 3 (67, blend 00080008) -> additive 9 (68)** | only own clear; 7e3 vs 7e3as16 = same host format R16G16B16A16_SFLOAT (render_target_cache.cpp:1766), no transfer | 1C81C000 (HDR) |
| D  | 69-93 | post: color 8888 written over Z@668 (69), 16_16 @240, bloom, tonemap, 1280 final | mixed | bloom chain, 1CC18000 frontbuffer |

**Key fact:** depth @0x668 is *cleared again* at pass 62, so G-buffer depth (A) and HDR depth (C) are separate lifetimes -> segment C is self-contained (no EDRAM input), the cleanest first native target (~700 draws, the ~14 ms w960 work).

**Clears:** 12 per frame are 1-draw rect-lists at 4xMSAA half pitch (passes 22 25 27 34 37 46 47 55 59 62 73 76; ps none/A4A965C1, depth z-always-write). In rexglue each forces a 4x->1x ownership transfer; natively they are a loadOp CLEAR / vkCmdClearAttachments on our own image.

## C3 Resolve -> readers (what the native image must hold)
- 1C81C000 (C output) is read as fp16x4 by tonemap (tf0/tf1, s55) and as 16x4x EXPAND by bloom -> keep R16G16B16A16_SFLOAT with the 7e3 clamp [0,31.875] applied at resolve.
- 1C81C000 and 1CFB0000 are resolved 4x and 6x per frame with different contents -> address->image map must be versioned by resolve sequence (latest wins until next resolve to the address).
- 14 resolves have 0 readers in this frame (19F53000..19F5B000, 184B7000, 5 shadow-to-8888 Z copies, 18320000.., 1D134000 last, 1CC18000) -> candidates to skip only after checking cross-frame reads.

## C4 Texture cache rules (proven aw-nr-5..9)
2D views are 2D_ARRAY; signed view when fetch sign bits say signed (0x55); swap view is plain 2D; honour fetch clamp (dword0>>10&7, 6 = border transparent black); fetch slot may hold a vertex fetch (dword0&3==3) -> guest reads 0.

## C5 Command processor rules
Skip draws with edram_mode==kCopy (they are resolves); native work only after BeginSubmission(true); end render passes only via EndRenderPass/SubmitBarriers; no compute inside a big render pass; per-frame all-or-nothing decision before the segment starts; no SNORM16 RT on Adreno; image/descriptor lifetime = kMaxFramesInFlight (3); never write the game ring.

## C6 Cost model (release58 heavy frame ~47 ms)
w960 draws ~14 ms (unchanged while shaders are translated), RT switching ~10 ms, resolves ~4.3 ms, G-buffer ~3.5, shadow ~3.3. Native gain comes only when transfer + resolve + reload disappear together (XDroid lesson). Segment C native removes: 1 clear transfer, the EDRAM store/load around 62-68, and the resolve of 1C81C000 (direct binding).

## Step 1 (next, loop-gated)
Native segment C: own depth D24S8-equivalent + R16G16B16A16_SFLOAT image at 960 x h, render the guest-translated draws 62-68 into it (same pipelines, our attachments), clear natively, bind result as 1C81C000 v(C) to readers. Shadow check: compare our image with guest 1C81C000 after its resolve.
