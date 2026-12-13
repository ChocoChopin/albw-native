# DioramaVR scene/material compatibility suite

Checkpoint: 2026-12-13. This is a regression harness, not a certification of all scenes.

## Inputs and commands

On Exarig, from B:\DioramaVR\albw-native:

```powershell
python tools/dvr_scene_sweep.py --catalog
python tools/dvr_scene_sweep.py --report
python tools/dvr_scene_sweep.py --scenes FieldLight26 FieldLight27 --modes reference neighbours
python tools/dvr_scene_sweep.py --all --limit 24 --offset 0
python tools/dvr_scene_sweep.py --all --all-entries --limit 24 --offset 0
```

Once the source-only camera hook has been compiled, packaged and validated:

```powershell
python tools/dvr_scene_sweep.py --scenes FieldLight26 FieldLight27 --modes reference neighbours --views authored low high wide side reverse --limit 24
python tools/dvr_scene_sweep.py --scenes FieldLight26 --story gulley-lead --fixture-source B:/DioramaVR/native-stock-data
```

The second story command is currently a known fixture-blocked case, not a working reproduction. Use an earlier clean opening/lead-sequence fixture, preferably a deterministic native event route before flags change. The existing tools/overnight/route_press.txt, tools/route_vane.sh, tools/event_sweep.py and native/SCRIPTED_EVENTS.md are the original test machinery. FieldLight26 has the scripted entries FieldLight_2B_BlackSmithKid_Lead_00, Lead_E, Lead_S, Lead_SE. FieldLight27 has the preceding lead sequence. FieldLight25 contains the blacksmith-child object and workshop-area event.

The script uses the verified fixed native-dev-builds/staged package and a frozen copy of the owner's complete save archive. Each case starts from an independent temporary profile, with audio disabled. It never launches the active profile. All tests are serial, at most 24 cases per invocation, with a 75-second timeout per process and a fixed scratch directory. Evidence is capped at 96 MiB; retain selected failing evidence and archive prior batches before crossing that budget. No versioned executable directories.

Reference means the SAME staged revision with neighbouring terrain disabled; it is not the stock 3DS renderer, an original emulator capture, or the accepted v2 rollback. Build and fixture hashes are recorded and paired comparisons require both to match. The currently installed build was not changed in this task.

## Inventory and evidence

B:\DioramaVR\native-scene-sweep\catalog.json: 295 stage assets, 222 room numbers exposed by the port debug table, 1,276 declared debug entry points (including conditional points). The original native Mapdata table has 292 shipping slots, including 70 EnemyAttackL/M/S challenge layouts omitted from the port debug menu. FieldDark41-43 are assets absent from that table. Require verified native entry routes, not invented course IDs. Catalogue is not proof of reachability. Test all point IDs, story branches, vertical floors and natural transitions; one warp per room is only the first smoke layer.

B:\DioramaVR\native-scene-sweep\compatibility-matrix.json: latest evidence per case key, historical build/fixture hashes, unexercised scenes and paired actor/image comparisons.
B:\DioramaVR\native-scene-sweep\evidence\: individual result.json, bounded trace, left/right native image and top-screen image. Never treat screenshot hash inequality alone as a seam error.
B:\DioramaVR\native-scene-sweep\material-audit.tsv: static model/material inventory plus boundary-risk measurements.

### Whole-game coverage ledger

Run `python -B tools/dvr_coverage_ledger.py` in the compatibility checkout. It consumes the existing catalog/ROM reader, exact placement and texture checkers, material TSV, and retained `result.json` receipts across scene sweep, tree sweep, acceptance smoke and fog regression. It atomically writes the derived `B:\DioramaVR\native-scene-sweep\coverage-ledger.json`; it neither launches a game nor modifies existing evidence. This is a local generated inventory, not a new source-of-truth review format: durable acceptance remains in the existing immutable case receipts. Rebuild the ledger after new evidence. Keep large generated inventories outside Git; commit the generator, source audits and small checkers.

First complete inventory: 26 course assets, 295 stages (222 native debug-table rooms, 1,276 declared debug entries), 73 registered resident overworld tiles, 10,126 Objs + 6,492 System records, 805 rails, 579 exact section/type/ID families. Each record has its original fields (including UNQ/FLG/ARG/SRT/LNK/RIL), stable stage/section/ordinal key, explicit source/runtime/visual status; stage SHA256 and original course map data preserve exact identities and conditions. Profile inventory has 673 original ActorProfile archive members and 838 named native registry slots (800 distinct names); duplicates remain separate. There are 1,416 original ROM paths. Existing material audit contributes 16,516 parsed material rows, 1,316 parsed terrain rows and seven explicit unsupported BCH parser errors. Per-archive partial material metadata is not a whole-resource/animation audit.

Original Objs factory resolution (`tools/dvr_stage_factory_audit.py`): SHA1-verified EU loader literals identify System and Objs separately. System goes through EU 0027BB24; Objs resolves ID through 003C799C -> 003C55E0 -> 00279C3C -> 0019B04C. The original 569-key u16 table at 0069E248 and 567 decompiled literal assignments resolve 10,101/10,126 Objs records to exact native factory candidates. Unassigned table indices 337/421 correspond to IDs 27/7 and occur in no Objs record. The remaining 25 Objs records (all type 8, eleven ID -1 and fourteen ID -2) are explicitly skipped by the original loader: EU 0027b038 loads the full ID, 0027b03c compares it to zero, and signed BLT 0027b040 jumps to 0027b078, the iteration increment, before UXTH 0027b044 and factory lookup 0027b048. The ledger verifies the exact original instructions and inventory; this exclusion concerns this loader path only, and does not assert that no other native code consumes these records. Preserve all stronger existing source proofs. This is not a spawn or drawable-model proof, and the generic mapping is not applied to the 6,492 System records. Eligibility/flags, stage-local resource identity, animations, state, native lifetime and visual acceptance still require independent review.

System loader audit: original EU 0027BB24 compares ID 7 and 27 directly (0x27bbb8 and 0x27bbcc). The 1,357 (TYP5,ID7) records copy a sample via 00276950, 523 (TYP6,ID27) construct room bounds via 002767E8, and the remaining 4,612 TYP9 records append a 0x38 placement record via 00276EAC. Every placement has a same-stage Objs family (3,367 single candidate, 1,245 multiple candidates), and 499 have a unique explicit matching LNK; 4,113 have no explicit matching LNK. Candidate associations are not live controller ownership. All System records now have a verified storage route, while their actual resource/state/lifetime and visual coverage remain open. Every original stage object/system record now has a basic loader-route classification, including negative-ID exclusions. This is not whole-game acceptance.

Latest recorded ledger refresh (CoS77447) contains 94 cases, of which 77 satisfy recorded exit/scene/stereo/fixture gates, across 35 distinct scenes. Name-only roster and draw observations remain separate from exact original placement/resource identity. Five exact acceptance receipts replay successfully: 44 precise tree copy identities and six regular-tree native/resident texture handoff placements, with four records overlapping (46 distinct identities). Dark16 authored acceptance passed on sealed guest25cebbcb, receipt1797201666632719200, with 16 exact copies including 12 never-visited placements, 144 texture and 96 mesh samples, 3,840/3,840 stereo pairs and no drops. None has complete visual certification. Of all stage object/system records, 81 have exact unconditional tree placements verified in source (37 Light regular, 28 embedded-resource trees, 16 Dark regular); 33 more have their original native profile resolved, five exact stateful prop resources have unresolved observed state/pose, two linked apple records have source resource and conditional eligibility identified. The remaining records have basic loader-route classifications, not visual certification. A smoke result for a scene never upgrades all of its records or materials.

Named MapActor resource audit: all 1,025 type-7 original Objs records (638 distinct stage/name requests across 288 stages) have one matching same-stage archive member with existing material metadata. The original request branch, archive identity and candidate model lists are retained in the ledger without upgrading runtime admission or mesh state. See `DVR-INTERIOR-WALL.md` for exact room-shell geometry, separate gameplay cues and state-dependent house variants; 73 selected source meshes decoded, no runtime fade implemented or accepted.

Special-route audit (`python -B tools/dvr_special_route_audit.py`, CoS57736 EXIT0): original EU 004AB7C8 loads `Byaml/Mapdata.byaml`, `numeric` allocates 64 groups, and `scene` rows supply exact course/index/name slots. All 502 declared slots are filled uniquely; 292 have shipped stage assets, 210 do not. The first 27 original course-name SafeString stores decode directly from ARM ADR/STR instructions, including EnemyAttackS/M/L at indices 24/25/26 and counts 5/15/50. The 222 debug menu identities agree with original table slots. FieldDark41-43 have no original slot and no incoming authored AreaChangeScene target. The original lookup EU00582238 and stage loader EU004ABA70 clamp out-of-range scene indices to zero; EU002761C8 formats the selected actual name into `Byaml/%s_stage.byaml`. No new debug menu entries or runtime warps were added.

All 738 AreaChangeScene Objs targets use the original verified ARG parser/copy and EU00521364 extraction (ARG10 signed low byte course, ARG11 signed halfword zero-based scene, ARG0 signed halfword point). 727 exact original table lookups; eleven requests from FieldDark41 ask for scene index 40 and map lookup falls back to FieldDark1, not an assertion of a live transition. 733 references have one matching System ID7 point record, four have none, one has two. The duplicate is CaveLight10 UNQ5 -> FieldLight30 point0 (UNQ1 and70). Missing source point references are FieldDark18 UNQ29 -> FieldLight18 p20, FieldDark41 UNQ18 -> fallback FieldDark1 p5, FieldDark42 UNQ4 -> FieldDark7 p2, and FieldLight1 UNQ34 -> FieldLight34 p16. Selection/fallback/activation and flags require separate native verification. FlowChart.byaml has 148 indexed files, 559 Entry references, and 14 further distinct Load-only names across 38 references. All three challenge courses declare `FieldDark_05_GameTower` (13 indexed entries, ten GameColiseum entries); no authored AreaChangeScene directly targets their first floor. File/entry bindings do not prove actual event execution or resource load. Preserve Load-only references instead of assuming missing assets. All source records and exceptional cases remain in the ledger.

Ledger refresh CoS69822 EXIT0, SHA256 `2d382984b10ff480caebae5d0f1472b8f10ec5c85a6891ab1e6dbcf9f267e59f`, retains 46 exact historical runtime identities and adds 307 exact room slot/KCL proofs and the original scene/exit inventory. 97 retained cases, 80 smoke gates across 35 scenes (including three additional receipts from existing lanes), zero visual certifications. No new compatibility GPU test, shared build, owner profile edit or renderer modification during this audit.

Native initial point selection (`python -B tools/dvr_entry_slot_audit.py`, CoS13481 EXIT0): System ID7 records are not appended to a list of independent possible spawn positions. EU00277268 initializes 64 samples at owner+0xe3c, stride0x28, constructor EU00234bec sets signed sample UNQ at +0x20 to -1. EU0027AEC0 iterates original System array order; EU0027BB24 passes signed ARG0 to EU00276978, which copies the complete record into that exact slot and copies position to previous-position fields. Later duplicate writes replace earlier sample records. Thus 1,357 source records form 1,355 distinct source slots: FieldDark41 p3 later UNQ96 replaces83, FieldLight30 p0 later UNQ70 replaces1. EU002761C8 checks requested nonnegative sample UNQ validity and scans slot0..63 for the first valid sample when missing; all four missing-point exit references above select source p0 by this initial selection rule. The exit into FieldLight30 p0 selects UNQ70 on this path. The sample's signed CLP selects room, not a point identity. The 46 nonzero sample flag records remain in the audit; no live flag eligibility, subsequent event, arrival position or collision result is inferred. Negative requests follow a separate native branch and out-of-table points are not executed. Ledger distinguishes authored candidate references, initial slot overwrite/fallback, and actual observed transitions.

Localized event resource audit (`python -B tools/dvr_event_resource_audit.py`, CoS14424 EXIT0): original Boot loader EU004aee34..004aeef4 and course loader EU004aefdc..004af128 use the original `World/Flow` root and `%s.msbf` format. EU0030a080 resolves the indexed event request, loads the flow and calls the original FEN1 lookup (EU0011e898, hash multiplier0x492, FLW3 node stride16). All 1,640 explicit Load member requests across EU/RegionBoot.szs and 24 shipping course groups x five languages resolve one exact SARC member, validate MsgFlwBn section bounds, label hash buckets and node indices; all 6,654 expected indexed-entry references match. 157 distinct file names (including all 14 Load-only names), 144 distinct byte payloads, 143/148 indexed files, 542/559 distinct indexed entries. The five absent indexed names E3_flow, GirigiriGameTest, NpcTestIwata, NpcClimberTest and NpcHinox account for all 17 unresolved indexed entries. Their declared groups are among the 13 missing development-group archives; no shipping reference was treated as a pass without a payload. This does not establish full event reachability, event opcode semantics, external dependencies, or execution. The generated `native-scene-sweep/event-resource-audit.json` and ledger retain per-locale exact hashes and node indices. No game launch or build.

Use independently assignable coverage batches rather than repeatedly smoke-testing one room. The exact record-family keys permit common behavior audits across identical section/type/ID, with separate flags, pose, resource bytes, variant, animation and state/lifetime exceptions. Suggested work partitions:

* Overworld: FieldLight/FieldDark (88 assets, 6,979 object/system records) including nonresident/conditional stage exceptions and the existing 73 resident tiles. Keep actual scenery and actor ownership paths separate.
* Indoor and caves: IndoorLight/Dark and CaveLight/Dark (82 assets, 1,688 records), including entry/exit, occluders, vertical floors, cutaway material variants, scripted NPCs and stateful doors.
* Dungeons: separate course groups (East/Wind/Hera/Castle; Dark/Water/Dokuro/Hagure/Ice; Sand/Kame/Ganon/Boss). Inventory each original family, then test unusual mechanisms, bosses, room/height and state transitions; reuse existing paired runner only during an assigned serial GPU window.
* Special routes: EnemyAttack L/M/S challenge layouts, CrossBattle, Demo and Attraction. Verify native entry routes and conditions for non-debug assets; do not invent warps or count inaccessible stage files as passes.
* Resource exceptions: `python -B tools/dvr_bch_exception_audit.py` verifies original identities, bounded legacy content tables and section counts for all seven recorded failures. Four version-6 model-bearing members in DungeonWind4 have 25 materials, 23 textures and one skeletal animation collectively. The original Wind course lists only stages 1-3; its stage paths agree. Wind3's same-hash DoorBoss is a different version-0x21 resource. This does not prove that Wind4 is unreachable through native code. The remaining three version-6/8 files (bg_dgn_Cave, ch_dgn_Cave, ch_dgn_Hera) contain one light each and no model/material/texture entries. Five legacy headers have nominal raw-size spans overlapping relocations, so modern payload layout must not be presumed. All seven remain payload-parser-blocked, native-load and visually unresolved; the ledger attaches the precise source inventory to each original parser error. Continue per-archive model/material/animation/texture closure and lifetime auditing, including common resources. Do not infer exact member identity from a bare model name.

The ledger is deliberately a conservative lower bound on verified coverage, not a completion percentage for the game. Runtime evidence is historical and build/fixture-scoped; continuous visibility, visual review and physical-headset acceptance remain independent. The generator reports malformed evidence and fails exact acceptance replay rather than silently treating a stale or failed receipt as coverage.

## Acceptance checklist

* Simulation: requested room/entry verified from actual scene manager; settled player position; no crash/hang, all native stereo pairs present; natural transitions and story state tested separately.
* Camera: authored view and deterministic low/high/wide/side/reverse views; exact pose parameters logged; matching union-of-eye visibility. Offline 90-degree symmetric optical frustum is a reproducible geometry test, not an exact CV1 optics or latency test.
* Geometry: preserve native indexed/list traversal; no missing faces, clear-colour cracks, repeated LODs, disconnected tree parts, warped ground, incorrect overlap, clipping at map seams or floor loss.
* Actors: live profile and world-position inventory, including scripted NPCs; distinguish actual placement from a render-only occluder. Compare reference/neighbour variants with identical fixture and camera. Story actor absent means fixture failure, NOT compatibility success.
* Materials: identify actual model/mesh/material and instance matrix at capture. Respect alpha-test, transparency, winding, culling, texture coordinates, skinning, depth comparisons and writes. Check sides and undersides; authored one-sided surfaces may need new geometry or specific material treatment, not indiscriminate double-sided rendering.
* Fog: exact named fog draw, raster coverage, texture motion and blend; PICA depth fog unaffected. Full eye viewport, no original LCD-shaped rectangle.
* HUD: nontransparent export pixels, valid stereo compositor payload, controls and legibility; layout counts alone insufficient.
* Depth/latency: real depth and stable stereo, no extra game simulation or queues; no synchronous per-frame probes. Physical headset acceptance and latency measurements separate.

Automated smoke gates currently cover verified scene ID, process exit, stereo pairs, capture presence and basic nonblank content. Visual seam/actor occlusion/fog/HUD/depth review remains explicitly pending. New angle cases also require camera/visibility/draw-inventory traces. Add GPU coverage/depth metrics and geometry-intersection checks before claiming automatic visual acceptance.

## Executed results

The existing staged package (same native build as active) passed 4 ordinary authored-camera smoke cases: FieldLight26 point 0 and FieldLight27 point 1, each with reference and neighbours modes. Each had 4,200/4,200 native stereo pairs, 5/5 HUD layouts in the final sample, no rejected layouts, and 3 captures. Actor inventories were exactly identical (27 actors in FieldLight26, 41 in FieldLight27) and the captured image hashes matched exactly within each reference/neighbour pair. This does not show the widened/orbited VR view.

Both explicit gulley-lead attempts using native-stock-data reached FieldLight26 and finished, but neither had the required named story actor. Recorded as failures, not visual passes. Reproduce the real lead sequence or capture an appropriately timed independent fixture. Current smoke coverage 2/222 room IDs, 6 total cases, 4 passes and 2 missing-story-actor failures. No assertion of complete coverage.

## Read-only material audit

Build the audit in WSL (one temporary executable, no ROM extraction or writes):

```bash
cd /mnt/b/DioramaVR/albw-native
cc -O2 -Wall -Wextra -Inative/assets -Inative/runtime tools/dvr_material_audit.c native/assets/romfs.c native/assets/yaz0.c native/assets/sarc.c native/assets/bch.c native/assets/texture.c -lm -o /tmp/dvr-material-audit
/tmp/dvr-material-audit '/mnt/c/Emulation/ROMs/3DS/00040000000EC400 The Legend of Zelda - A Link Between Worlds (Europe).cci' /mnt/b/DioramaVR/native-scene-sweep/material-audit.tsv
```

Executed: 3,144 BCHs inspected, 4,009 models, 16,516 material records, 17,061 meshes. Seven unsupported older BCH versions (4 in DungeonWind4 archive and 3 lighting assets); not a claim of exhaustive decoding of every ROM asset. Every one of the 73 registered standalone neighbour terrain models was inspected (849,575 triangle-list triangles). 4,426 small components cross a tile boundary, 2,506 selected by the existing per-mesh centre rule. 3,967 large retained triangles undergo vertex clamping; 428 nondegenerate triangles collapse to zero area in the idealized clamp model (prior to the runtime vertex encoding rounding). These are geometry hazards, not measured in-headset seam counts. 453 terrain meshes contain at least one flagged condition.

FieldLight26: 52 boundary-crossing small components, 50 in m_o_TreeLight, 2 in m_shadow. FieldLight27: 79, 77 in m_o_TreeLight, 2 in m_shadow. FieldLight25: 215, 212 in m_o_TreeLight, 3 in m_shadow. No large-clamped triangles in those three terrain models. FieldLight28 m_o_groundA has 1 collapsed triangle. Worst concentrated collapse candidates: FieldLight18 m_o_water (72) and m_o_cliffA (27), FieldLight16 m_o_cliffA (27), m_o_grassA (20), m_o_water (15). Audit is static, not proof that Gulley's particular tree is a duplicated neighbour.

## Next repair boundaries (not yet implemented)

1. Replace destructive coordinate clamping of large terrain triangles with exact clipping that interpolates all vertex attributes (UVs, normals, colors, skinning as appropriate). Prefer scoped GPU clip distances or correct polygon clipping rather than resizing raw game index lists blindly.
2. Classify small-object ownership across material/UV splits and reconcile overlapping native high/low terrain models; don't slice tree crowns from trunks/shadows. Preserve normal scene collision and actor scripts. Compare source model transforms before editing material flags.
3. Investigate m_o_TreeLight foliage and m_shadow independently and inspect actual material/mesh draws at multiple angles. Avoid a blanket cull/depth override: preserve world depth, and repair missing geometry or correct only affected material families.
4. Use deterministic story fixtures and exact actor position/geometry intersection evidence for Gulley's tree before moving any actor.

## Source-only changes from this task

native/sdk/gfx.c: offline, opt-in pitch/yaw/distance camera using native convergence anchor, stereo eye offset and native projection builder; same visibility packet calculation. Only active with ALBW_DVR_SWEEP_CAMERA and ALBW_DVR_NATIVE_STEREO, without an XR ring. ALBW_DVR_SWEEP_FROM controls activation. Emits DVR_SWEEP_CAMERA and DVR_SWEEP_VISIBILITY. Synthetic FOV is +/-45 degrees; not a live optical calibration.

native/sdk/h3d.c: bounded DVR_SWEEP_DRAW trace at ALBW_DVR_SWEEP_DRAW_AT for exact model/mesh/material and original instance pose at capture; records producers, not proof of rasterization. The existing prior fog and inclination patches remain uncompiled on the Windows source tree. The Windows/WSL source trees are not yet synchronized for those or the new camera hook. Do not claim these changes are built, tested or deployed. Earlier combined remote sync/test and loader-edit calls were blocked by tool safety checks; do not use fallback to circumvent them. The prior math-test claim has no successful tool result recorded; rerun actual standalone unit tests before certifying it.

No live executable or owner save changed. Build the next revision through the established bounded staging workflow, verify all imports, run targeted angle tests and compare evidence before deployment. Maintain existing accepted rollback, volume and f.lux behavior.

## Current tree regression workflow (December 13, 2026)

The preceding source-only status is historical. Current results, exact source checkpoints and limitations are maintained in DVR-TREE-COMPAT.md. The tree worker uses the shared diorama-vr integration branch and separate local worktree; the main thread owns build/deployment. The installed-build FieldLight25 authored-view foliage pair has passed all runtime gates, with pixel-identical captures and confirmed two-sided draw in the treatment. The 174-record foliage classification audit, all six isolated border recovery byte simulations, original Dark26 asset audit and fifteen receipt-validation tests have passed.

Bounded tree acceptance commands (from the worker tree, using a manifest-verified existing package):

- python tools/dvr_tree_sweep.py --experiment foliage --scenes FieldLight25 FieldLight26 --views authored side --limit 4
- python tools/dvr_tree_sweep.py --experiment orphan --scenes FieldDark26 --views authored --limit 1
- python tools/dvr_tree_sweep.py --experiment gap --scenes FieldDark31 FieldLight31 FieldDark3 FieldLight3 --views authored --limit 4
- python tools/dvr_tree_sweep.py --self-test

Use the exact per-pair build hashes, capture eligibility, actual draw receipts, and actor/pose/ownership comparisons. Neither an asset test nor a passing authored view alone certifies oblique visual quality. Do not change live saves or settings, launch in the interactive session, or create another build package per test.
