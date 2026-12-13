# Actor continuity across overworld areas

Compatibility lane, 2026-12-13. Host analysis and prototype only; no renderer or gameplay change. The normal full-world mode and accepted world fog remain unchanged. Visual Continuity owns native lighting/flash/shadow implementation; Main owns compiled stages and deployment.

## Native lifetime and visibility

The original EU executable (SHA1 `2aeee593a695f2ce1196b844026567f227472f0b`) and linked decompilation support the following distinctions:

- `00324A1C` / `00324A18` obtain `0014F794`'s range result. Its threshold is actor +0x3ac, compared against camera-relative squared XY from `0051D588` applied to actor world position +0x3d0. The original zero literal is at EU 0x14f7f8, camera global at 0x14f7fc -> 0x708998 and room global at 0x14f800 -> 0x70c8e0. Negative threshold skips both the distance and room test. Otherwise `00581C9C` performs the room check using actor +0x54. Raw ActorProfile ExecutableDistance values alone do not establish the actor's effective threshold.
- `004BFD14`'s current VR render override separates model visibility from the native state (+0x471, +0x915); explicit hides and secondary suppression still matter. Shadow object +0x78c uses the native range result via `00151148` -> `002C34A4`, upstream of the individual caster visibility check. The latter registers/unregisters the volume (`shadowobj+0x1c`, flag +0xa1, type +0xa2, manager *0x70BCD0 +0x118+0x10*type). Changing caster culling alone cannot recover an unregistered shadow. Preserve legitimate room/hidden-state and actor simulation semantics when investigating that gate.
- `004CEF4C` consults `00584150` for owner validity: a nonzero owner handle must resolve through the actor manager, with actor +0x2d6 set and +0x2d7 clear. `004C5100` moves removed actors to the deletion list; `004C4674` removes their handles via `001E5810`, then invokes destructor +0xc and heap +0x10. `001E0AF4` clears native resource group `5-m1fa0` and releases that group's resources/heap. BOOT_LOG 174 documents a real use-after-free in an artificially persistent debug-spawned actor after an area change: its animation data was freed. The exact generic area-wide deletion trigger is not yet identified here. Do not reuse an actor pointer, model instance, skeleton pointer, shader command blob or borrowed stage texture once its owning generation can be released.

## Transition lighting handoff evidence (Visual Continuity)

On sealed guest a40e8a9a, retained trace receipts contain three all-area rebinds on the exact native crossing frame:

| Evidence | Frame | Resident terrain rebinds | Old -> new |
|---|---:|---:|---|
| Owner, Light27 -> Light26 | 102325 | 37/37 | 12 -> 15 |
| Light11 -> Light10 | 3661 | 37/37 | 12 -> 15 |
| Dark18 -> Dark21 | 3656 | 36/36 | 0 -> 3 |

Original EU calls `0016b644` and `0016b848` -> `00130134` walk the TaskRender all-model list (+0x50). The original globals at `0016b654`/`0016b87c` both point to 0x70b960. `0013014c` calls EU `004cf4f4` (USA `004CF51C`), which checks model+0x54 for an owner pair. The constructor `004CE0BC` allocates the pair even for ownerless instances; it only copies an active actor context and handle when present. A nonnull pair that cannot resolve a live actor takes the default environment (`00522E00`, EU `00522dd8`, global 0x70bb18), not the owner's virtual +0x2c. Both paths branch into EU `004ce7dc` / USA `004CE804`. That updates per-material lighting indices and model+0x15c. Detached terrain participates in this native global walk via its usual factory registration; `nt_sync_light` corrects the resulting default back to the tracked active terrain environment. Do not bypass native lighting changes for ordinary actors.

The native room fade `00582014` multiplies model+0x158 by room+0x3f8 and uses room+0x3fd to choose a mode for vtable+0x18. Reading model+0x154 alone is not a complete audit of this fade. The rebind evidence is exact state/ownership evidence, not proof of a visible flash. The owner distinguishes the visual flash from frame-time spikes; actual before/at/after crossing imagery and lighting/fade capture remain necessary.

## Why an actor roster is insufficient for scenery

`tools/dvr_actor_native_audit.py` resolves five original stage objects using the native 0x69e248 stage-ID table and `003C5604` profile literals, verifies original archive SHA256 and model layout, and optionally verifies the three existing crossing receipts. It makes no writes to ROM/save/fixture. Each resource below has no external textures, but the original gameplay data prevent unconditional render-only admission:

| Area / UNQ | Original profile | Model | Actual geometry and state issue |
|---|---|---|---|
| Light11 / 89 | 240 MojTreasureBoxS | TreasureBoxS | 4 meshes, 0 bones; item/state arguments nonzero |
| Light11 / 133 | 184 MojDoorChurch | DoorChurch | 1 mesh, 5 bones, rigid palette 4/3/1/2; FLG 0/4/0/210 |
| Light11 / 129 | 280 MojTelephone | Telephone | 1 mesh, 6 bones, rigid palette 0/2/3/1/4/5; ARG6=928 |
| Dark18 / 124 | 281 MojTelephoneDark | TelephoneDark | same six-bone palette; ARG6=935 |
| Dark21 / 33 | 281 MojTelephoneDark | TelephoneDark | identical embedded BCH to Dark18, separate instance, ARG6=939 |

The phone animation names include start/save/wait/tornade/appeal. A still bind-pose model need not resemble the observed animated one, and a chest with no skeleton can still change visible meshes. The existing game renderer's `005683D0` uses skeleton+0x14 world matrices, each 0x30 bytes; smooth palettes combine bone world with original inverse bind (+0x2c), rigid palettes use bone world directly. Consequently the new audit does not pretend that resource hash plus world transform constitutes a complete snapshot. Existing verified tree/scenery whitelist remains the only admitted class; dynamic/player/NPC/trigger classes and unverified stateful props remain native-only.

The reference retention policy keys snapshots by course, world lifetime (including same-course warp/reset), native scene generation, verified authored UNQ, profile and model slot. It requires an actual visible native submission, independently owned resource and exact material/pose/mesh evidence, and valid conditional state. Only draw a retained copy when the originating area no longer has a live native generation; re-entry, course/world reset or state-epoch invalidation reject old copies. Do not keep gameplay actors alive to achieve continuity. The first runtime candidate should be one explicitly audited prop with observed material/mesh and pose state, bounded visual-only independent storage and a tested native-to-copy-to-native handoff, after the relevant state predicate is understood. No such positive runtime snapshot exists yet.

## Optional inactive-area mask, separate from existing fog

`tools/dvr_actor_continuity_policy.py` is a host-only reference model using all 73 exact registered Light/Dark tile rectangles. A reveal field for area i is `r_i * (1 - smoothstep(distance_outside_rectangle / feather))`; the mask is one minus the maximum of these fields. This is a continuous world-XZ field, avoiding overlap darkening and unequal-size boundary seams. The 2-unit feather and 12-frame transition are prototype parameters, not a chosen user default. Readiness comes from actual native scene generations/resources, not merely an area index or camera proximity. A current playable area is always fully revealed. A neighboring area may ramp open only while native-ready, then must reach full reveal before activation; the old area may ramp closed while it remains native-ready after handoff. Early teardown/late load is explicitly flagged as an unprepared handoff instead of reported as smooth. Never delay gameplay or keep native actors alive to satisfy a visual transition. If native readiness cannot provide a sufficient overlap, the smooth masked mode requires independently retained eligible visuals or a different transition design; instantaneous changes cannot be eliminated by the math alone.

Potential minimal renderer integration: a separately toggled mask applied in the world scene using true world-XZ per fragment (identical field for both eyes) or an audited world-depth reconstruction pass before HUD/scanout. The render surfaces in `native/render/render.c:surface_alloc` use sampleable GL_DEPTH24_STENCIL8 textures, whereas platform final buffers use renderbuffers, so post-scanout depth reconstruction is not available by assumption. A reconstruction pass must use the actual eye projection/viewport/depth convention, not a captured legacy replay camera; it must not sample an attached output texture. For a shader field, supply only the bounded ready-area set, preserve original texture/alpha/discard/depth/stencil behavior and avoid masking HUD/effects with unrelated transforms. Neither method is proven for the native stereo pipeline's translucent surfaces yet. Preserve the existing fog's shader flags, colors, world extent, and timing; the new overlay must be explicitly disabled by default, never an implicit substitute for missing actor coverage. No runtime hook or shader change made in this pass.

Host verification: 145 same-course shared edges, five reveal fractions per edge, exact near-boundary numeric comparison (max opacity jump 7.49975e-9 across 0.0002 world units), full clear current tile, prepared 12-frame activation/retirement sequence, failure for missing readiness, early teardown and stale generation/epoch/invalid transform or resource evidence. Actual real-world validation still needs per-eye images, active-area clarity, accepted fog comparison with toggle off, seam and reversal, same-course warp/reset, and measured cost; host tests certify policy only.

## Reproduction

From the compatibility checkout, with the existing original EU code and ROM:

```
python -B tools/dvr_actor_native_audit.py --code ../albw-native/build/rom/eu_code.bin --receipts ..
python -B tools/dvr_actor_continuity_policy.py --roster ../native-tree-sweep/evidence/FieldLight11-p0-neighbours-authored/trace.txt --roster ../native-tree-sweep/evidence/FieldLight10-p1-neighbours-authored/trace.txt --roster ../native-tree-sweep/evidence/FieldDark18-p0-neighbours-authored/trace.txt --roster ../native-tree-sweep/evidence/FieldDark21-p4-neighbours-authored/trace.txt
```

The owner live log can be replaced by a future deployment; the optional receipt checks require the actual preserved a40e8a9a log. The code/asset checks work independently without `--receipts`. No game launch or compilation is performed. Host audit CoS 76217 exited 0 (all five original assets and all three exact rebind receipts); policy CoS 71438 exited 0 (73 tiles and 145 edges). The next actual test remains exact Dark16 authored acceptance after ordinary Main integration of cecf2371 and a noncompeting GPU window; this is independent of the actor/mask investigation.
