# Interior fourth-wall source audit

Compatibility evidence for Visual Continuity, 2026-12-13. This is source geometry and native state analysis, not a fade implementation, runtime mesh admission list, or visual acceptance. Use the actual current room, resource instance, rendered primitive range and cyclopean camera relationship when deciding which surfaces obscure gameplay. The two eyes must agree on the selected wall and fade amount.

Reproduce in the compatibility checkout using the existing original EU ROM and extracted code:

    python -B tools/dvr_map_actor_audit.py
    python -B tools/dvr_coverage_ledger.py
    python -B tools/dvr_interior_wall_audit.py --output ../native-scene-sweep/interior-wall-audit.json

The JSON is derived local evidence; it is not a game asset or a runtime receipt. The audit preserves original mesh/node/material/layer IDs, bounds, connected-component geometry, planar triangle ordinals, material state, stage records and room bounds. A 0.35-unit plane proximity band identifies possible embedded components, and a 0.5-unit band identifies separate actor origins, only for authored identity transforms. Proximity does not establish attachment, animation, visibility or gameplay significance. Triangle ordinals belong to the source decoder's index-list order, not necessarily a native filtered draw range. All 73 meshes in five selected source models decode successfully; no unsupported geometry in this sample. Historical authored-pose smoke observations identify the MilkUra, Link, East1F00 and FallWall model names, but not exact visible primitive ownership; Rental is the alternate source asset.

## Native resource and state boundaries

The original EU executable (SHA1 2aeee593a695f2ce1196b844026567f227472f0b) uses a distinct type-7 named MapActor resource request in EU 00279C3C: TYP comparison 00279e50, reads NME, selects stage resource group +0x7728, formats MapActor/%s.bch and calls the resource loader 00504d20 before spawn. The exact native instruction words and request string are verified. Across 288 stages, all 1,025 type-7 Objs records (638 distinct stage/name requests) have one matching same-stage SARC member and existing material metadata. 19 have nonzero FLG, 518 have LNK, 319 have RIL. These are source resource candidates, not actual loaded instances or all visual producers. The full SARC index agrees with the bounded Yaz0-prefix parser in IndoorDark1, CaveLight1 and DungeonEast1.

IndoorLight1 house is instead type 1, ID179, UNQ1, profile288 MojRentalHouse. Factory EU00605c18 branches to constructor 0027e0f0. Original name table 0070c180 has idr_Link and idr_Rental; call 0027e140 to 00588bc8 selects the second on nonzero result (0027e148 conditional load). The same selected name formats both BCH and KCL requests. Do not assume live flag value from source ARG/FLG alone, or hard-code the historical Link mesh ID for the rental variant.

Independent painted-rupee actor UNQ65, ID289/profile300 MojRupeePaint, authored position (-6,1,-7.5) and rotation Y90, has its own factory EU00604ed8 -> 002403c4, model constructor 0014e428, animation constructor 0016a2fc, collision constructor 0054d93c. Original names RupeePaint_green/blue/red and cState_Appear/cState_Disappear are verified, with distinct animation/state control. This is a gameplay cue precisely on the wall plane, not a wall triangle to fade or discard. Actual active state and draw remain unresolved.

## Representative room geometry

| Stage / source model | Archive member hash | Structural wall mesh / node / material | Boundary |
| --- | --- | --- | --- |
| IndoorDark1 / idr_MilkUra | fd1a6347 | 6 / 22 / 18, m_wallUra | 32 triangles, all vertical, 5 planes |
| IndoorLight1 / idr_Link | 3026b53c | 5 / 18 / 18, m_wall | 26 triangles, all vertical, 4 planes |
| IndoorLight1 / idr_Rental | 25437700 | 2 / 11 / 16, m_wall | 34 triangles, all vertical, 4 planes |
| DungeonEast1 / dgn_East1F00 | cdce25fc | 1 / 4 / 8, m_wall0; 3 / 11 / 9, m_wall0_out | 156 / 110 triangles; shafts and outer walls at different heights |
| DungeonEast1 / dgn_East1F_FallWall | f942426a | separate rail mechanism; 2 / 2 / 2, m_wall0 | Do not treat as static shell |

All members are in Archive/<stage>.szs; exact SHA256 and detailed source ranges are in the generated audit. The tested structural wall materials use cull 2, depth write 1, blend enabled with source 1/destination 0 (effectively opaque). Simply changing alpha would not implement transparency. A render-only scoped blend/depth/order policy must preserve occlusion by other geometry, floor, native shadow, gameplay actors and opaque material state, restoring original state after the draw. Do not change collision or actor logic.

- Milk bar UNQ3 MapFixed, room bounds UNQ4, five separate NPC actors. Wall planes x=-6.75,-6,+6 and z=-16.25,-2 have separate photo, paper, candle, floor, furniture and mixed trim components. Wall material spans the entire shell; fade the obstructing surface, not the entire material or model. Preserve wall cues with appropriate independent treatment.
- Link/rental shell walls share x=-6,+6 and z=-10,-2, but front plane has 20/28 source triangles, respectively. Windows are separate meshes 16/12 at z approximately -2; photos are meshes 2/0, near x=-5.947; trim 7/3 includes both horizontal and vertical surfaces. Painted rupee UNQ65 lies on x=-6. Nine separate conditional rental-item actors must not be confused with embedded props.
- East dungeon member cdce25fc contains nine different room models dgn_East1F00..08; nine MapDungeon placements have ARG0 0..8 and distinct room-bound links. Room0 UNQ2 links System30. The observed model name is not proof of live slot resolution. Room0 wall mesh 1 extends y=-28..10, outer mesh 3 y=-30..10; facing and height vary even within one plane coordinate. Separate FallWall UNQ208/210 are near x=+/-4.5, DoorSwitch UNQ134/186 near z=-12, and other actors/entrance/floor components are separately identified. FallWall mesh1 material m_floor0 is actually 100% vertical. Its m_wall0 material name matches the static shell. Names, normal direction or distance alone cannot identify what may be faded. AreaDisableWallIn UNQ297/300 are separate native gameplay records; their semantics are not assumed or modified.

## Runtime acceptance still needed

First isolate an interior room with exact current instance/material and primitive provenance. Compare authored, low, side and reverse poses using identical build and fixture. Verify only the actually obstructing near planes fade, remaining walls/floor stay solid, pictures/windows/doors/paint/other cues remain legible, no incorrect through-wall actor visibility, no stereo asymmetry, no discontinuity crossing room boundaries or rotating across corners, no native state or collision change, and no significant GPU cost. Include the actual alternate rental state and moving dungeon mechanisms before broadening the policy. No new game launch was needed for this source audit; GPU work remains coordinated with Main/Visual.
