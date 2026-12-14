# DioramaVR architectural inclination compatibility

## First experiment: Kakariko entrance arch

This is a single-mesh render-only experiment, independent of tree ownership and scenery lifetime. No castle shell completion or other building corrections are included.

Original source: Archive/FieldLight16.szs, SARC member hash 0x1ba1b770, World/MapActor/fld_o_18.bch, original BCH SHA256 775435faebf94d4d54a582a167cf09cdd0c901cb130deff8c3e4d6810ae146fa. BCH 0x21, mesh 0, material 20 (m_sp_arch), 34 model meshes, 32 materials, no bones or submesh list, 142 authored triangle records and 257 referenced vertex extent. The arch is separate from the terrain, with local bounds x=20.23188..26.73032, y=-0.33128..4.56289, z=26.39438..28.77915. The field model is placed at world (-96,0,0). There is another m_sp_arch in FieldLight9 and a corresponding fld_o_11_low copy; neither is modified. The full Hyrule archive inventory found only the selected high-detail fld_o_18 arch and no fld_o_18_low arch material.

Both main pillar edges have dy=4.590199, dz=-1.647650 and an authored inclination of 19.745578 degrees toward negative z. The original model resource transform is identity, so this inclination is baked into its vertices rather than its instance rotation. The original grass mesh at both footings lies at y=0. Apply a proper local-space rotation about the x-axis at y=0,z=28.42 (the approximate ground-level center of both feet). The angle is 19.745578 degrees times (1 - existing inclination factor). Right-multiply the authored world transform by this local rotation. A ratio of 1 emits no extra transformation; 0 makes both measured post axes vertical. This is a rigid correction, not a shear or reconstruction of the arch.

### Runtime

native/render/dvr_architecture.h holds the calibrated pure transform. native/sdk/h3d.c scopes it to the full-course renderer, exact high-detail model/mesh/material counts and identity, static mesh layout and original center within 0.001 units. It restores the base world uniform immediately after the affected mesh. Existing actor correction remains independent; native geometry, textures, collision, gameplay and simulation matrices are unchanged. The ordinary visible-index-list path is retained and positive index submission is required for a bounded DVR_GATEWAY_INCLINE receipt. The receipt demonstrates command production, not GL rasterization.

- ALBW_DVR_GATEWAY_MODE=dynamic (default): follow the current actor inclination factor; a neutral actor factor leaves the original arch unchanged.
- ALBW_DVR_GATEWAY_MODE=upright: force the fully straightened gateway in full-course mode for an isolated comparison.
- ALBW_DVR_GATEWAY_MODE=authored: leave this gateway exactly as authored.

The correction follows cyclopean stage elevation, not individual eye direction. Existing camera frustum/mesh selection and authored shadow geometry are not modified. At full correction, vertices move up to 1.69009 native units. Inspect the arch at grazing views and across the native/resident handoff, including ground shadows and collision silhouettes, before expanding this technique to other architecture.

### Verification

Executed python tools/dvr_gateway_audit.py on the original ROM. Both measured pillar axes agree with the calibration; grass is level at both feet. Six settings (0, .25, .5, 1, 1.5, 2) preserve all triangle edge lengths and the ground-level rotation axis, and all authored below-grade vertices remain embedded. At ratio 0 the highest embedded vertex is y=-0.28076; at ratio 2 it remains below ground at y=-0.03809.

Compiled and ran tools/dvr_gateway_transform_test.c with C11 and -Wall -Wextra -Werror in an isolated temporary host directory. Exact Git blobs e0e1a23599b82f6c96207d8d66771931c513920a and 262755024d9fcfd5c3845e5a4d9eddabf067f53f verified before compilation. All 22 cases passed: 16 rigid correction settings, six invalid/neutral settings.

Visual A/B from the existing worker tree, after normal integration:

    python tools/dvr_tree_sweep.py --source staged --experiment gateway --views side --limit 1

This defaults to FieldLight16, world inspection target (-72.52,2.2,28.1), distance .6 m, with the same original save fixture, camera, actor, terrain and ownership checks as the tree regression. The control selects authored and treatment selects upright. Require the exact gateway mesh in both capture-frame inventories and the positive corrected-list receipt at frame 4199 only in treatment. Keep the current image/framing gate; do not infer pixel acceptance merely from the transform test.

Both staged and installed package preflights on December 13 lacked the gateway-specific marker; neither launched a comparison. The source implementation, measured calibration, tests and isolated A/B harness are published on the shared diorama-vr branch for the main thread's ordinary build/deploy workflow. Runtime visual acceptance remains pending.

### Second gateway: isolated high/low correction

`python -B tools/dvr_gateway_lod_audit.py` verifies the original FieldLight9 `fld_o_11` mesh 1/material 12 (212 triangles) and FieldLight16 `fld_o_11_low` mesh 1/material 10 (38 triangles). The exact SARC member/hash and source BCH SHA256 are checked. Their two main pillar axes match in local geometry within 0.0001 units; measured tilt is approximately 19.7455 degrees. Both models have identity resource transforms and level grass at the footing. An independent high-detail footing average at z=11.80595 would allow an embedded vertex above grade at ratio 2; it is not a safe shared pivot.

A common local pivot at y=0,z=11.84 lies inside the intersected admissible interval [11.8259766,12.7660435]. Endpoint inequalities prove all originally embedded vertices stay embedded over the entire ratio [0,2]; the audit additionally checks six ratios, rigid edge lengths and the matching pillar angle. At full correction the largest displacements are approximately 1.6773 and 1.6092 native units in high and low detail respectively. FieldLight9 UNQ12 and FieldLight16 UNQ309 have authored world translations (-80,0,-48) and (-80,0.00000516,-48), respectively. Both have identity linear transforms. The production admission additionally requires an observed matching world matrix, exact resource and mesh identity, flags, counts, center and material. It does not admit arbitrary arches.

`ALBW_DVR_GATEWAY_MODE=paired-upright` isolates the second pair at ratio 0; `paired-dynamic` follows the existing actor ratio. Other settings retain the original first-gateway behavior and leave the second pair authored. The ordinary actor-strength default remains zero. All admitted meshes restore the base world uniform after emission. `DVR_GATEWAY_INCLINE` retains its positive-visible-list meaning; `DVR_GATEWAY_ROUTE` separately identifies list, raw and alternate producers with command offsets, exact instance/mesh, material, world translation and pivot error. Neither receipt alone proves rasterization. `tools/dvr_gateway_admission_probe.py` compiles the actual admission against the three original relocated assets, including mode, placement and identity rejection controls. Live selected-mesh identity, culling, shadow and matched raster acceptance remain required; do not enable the pair by default on the basis of the host proof.
