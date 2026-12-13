#!/usr/bin/env python3
"""Read-only verification of private tree-sweep result JSON, never runs the game.

Placement acceptance reconstructs the 28 exact System records from the
original stage files (no geometry/archive audit). Texture acceptance compares
native dictionary provenance with sampled draw-producer texture payloads. Neither
mode certifies rasterization, continuous visibility, or owner acceptance.
"""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re

KINDS = {(0, 122): ("TreeStumpLight", 7), (0, 251): ("TreeLight_Yellow", 3),
         (1, 123): ("TreeStumpDark", 11), (1, 545): ("TreeDark_Yellow", 3),
         (1, 546): ("TreeDark_Red", 4)}
REGULAR = {"TreeLight": "TreeLight", "TreeDark": "TreeDark", "TreeApple": "TreeLight"}
# Original fld_o/u_Common texture objects: all three unit command blobs
# agree on these dimensions/formats. Packed size matches H3D_TEXADDR.
ORIGINAL_TEXTURE_LAYOUT = {
    "shadow": (32 | (64 << 16), 12),
    "TreeLight": (128 | (256 << 16), 13),
    "TreeDark": (128 | (256 << 16), 13),
    "TreeLight_nrm": (128 | (256 << 16), 12),
    "TreeDark_nrm": (128 | (256 << 16), 12),
}
PAIRS = {(0, 1), (1, 0)}
EPS = .001


def receipt(line):
    tag, fields = line.split(":", 1)
    return tag, dict(item.split("=", 1) for item in fields.split() if "=" in item)


def records(result, key):
    return [receipt(line)[1] for line in result.get(key, [])]


def number(row, key):
    return int(row[key], 0)


def close(a, b):
    return len(a) == len(b) == 3 and all(abs(float(x)-float(y)) <= EPS for x,y in zip(a,b))


def exact_positions(rom):
    from event_catalog import byaml, romfs_files
    from dvr_tree_boundary_audit import load_tiles, REPO
    tiles = load_tiles(REPO / "native/runtime/field_areas.h")
    files = dict(romfs_files(str(rom)))
    origins = {}
    for course in ("FieldLight", "FieldDark"):
        origins.update({x["NME"]: x["POS"] for x in byaml(files[f"World/Byaml/{course}_course.byaml"]())["SET"]
                        if "NME" in x and "POS" in x})
    found = []
    counts = Counter()
    for area,tile in tiles.items():
        stage = byaml(files[f"World/Byaml/{area}_stage.byaml"]())
        for obj in stage.get("System", []):
            key = tile["course"], obj.get("ID")
            if obj.get("TYP") != 9 or key not in KINDS:
                continue
            if obj.get("FLG") != [0,0,0,0] or len(obj["SRT"]) != 9 or obj["SRT"][:6] != [1,1,1,0,0,0]:
                raise ValueError(f"Unverified placement {area}/{obj['UNQ']}")
            found.append(dict(area=area, model=KINDS[key][0], unq=obj["UNQ"],
                              pos=[a+b for a,b in zip(origins[area], obj["SRT"][6:])]))
            counts[key] += 1
    if counts != Counter({k:v[1] for k,v in KINDS.items()}):
        raise ValueError(f"Unexpected original placement totals {counts}")
    if len({(p['area'],p['model'],tuple(p['pos'])) for p in found}) != 28:
        raise ValueError("Original placement identity is not unique")
    return found, tiles


def base_errors(result, guest):
    errors = []
    if result.get("build", {}).get("albw") != guest:
        errors.append("guest hash differs from independently selected sealed stage")
    if result.get("status") != "smoke_pass" or result.get("exit") != 0 or result.get("failures"):
        errors.append("game smoke failed")
    stereo = result.get("stereo")
    if not stereo or stereo[2] or not stereo[1] or stereo[0] != stereo[1]:
        errors.append("stereo incomplete")
    if not result.get("scene_confirmed") or result.get("actual") != result.get("expected"):
        errors.append("target scene unconfirmed")
    if not result.get("save_fixture"):
        errors.append("frozen fixture hashes missing")
    if not all(result.get("images", {}).get(f"dvr-native-{eye}.pam", {}).get("sha256") for eye in ("left","right")):
        errors.append("both eye captures required")
    return errors


def placement_audit(result, expected, registered, guest, point=0):
    errors = base_errors(result, guest)
    scene = result.get("scene")
    course = "FieldDark" if scene == "FieldDark18" else "FieldLight" if scene == "FieldLight11" else None
    if course is None or result.get("point") != point or result.get("view") != "authored":
        return dict(passed=False, errors=errors+[f"expected FieldLight11/FieldDark18 point{point} authored case"])
    placements = [p for p in expected if p["area"].startswith(course)]
    stages = records(result, "authored_stage_receipts")
    starts = [int(r["f"]) for r in stages if r["areas"] == "1" and r["area"] == scene]
    if not starts:
        return dict(passed=False, errors=errors+["final course seed start receipt missing"])
    seed_start = starts[-1]
    # Current native observations may precede first seeding by one frame.
    start = seed_start - 1
    frames = sorted({int(f) for f in result.get("draw_probe_frames", "").split(",") if f})
    if not frames or frames[0] < seed_start:
        return dict(passed=False, errors=errors+["post-entry draw probes missing"])
    end = frames[-1]
    final_stages = [r for r in stages if seed_start <= int(r["f"]) <= end]
    seen_areas = {r["area"] for r in final_stages}
    want_areas = {a for a in registered if a.startswith(course)}
    if seen_areas != want_areas or len(final_stages) != len(want_areas) or \
       [int(r["areas"]) for r in final_stages] != list(range(1,len(want_areas)+1)):
        errors.append("not all registered stages seeded exactly once in final course lifetime")
    # The planned cases never cross or warp after entry. Reject any logged
    # different scene in the final course seed/draw interval.
    route = [tuple(map(int,re.match(r"route: f=(\d+) course (-?\d+) scene (-?\d+)",l).groups()))
             for l in result.get("route_scene_receipts", [])]
    target = tuple(result.get("expected") or ())
    if not any(a[1:] == target and a[0] <= end for a in route) or any(a[1:] != target and start <= a[0] <= end for a in route):
        errors.append("final single-scene lifetime not verified")
    models = {p["model"] for p in placements}
    for line in result.get("tree_resource_failures", []) + result.get("tree_resource_rejections", []):
        if any(re.search(r"\b"+re.escape(model)+r"\b",line) for model in models):
            errors.append("resource failure: " + line)
    events = [r for r in records(result,"tree_instance_receipts")
              if start <= int(r["f"]) <= end and r["model"] in models]
    draws = [r for r in records(result,"tree_draw_receipts") if int(r["f"]) in frames and r["model"] in models]
    by_place = defaultdict(list)
    for r in events:
        matches = [i for i,p in enumerate(placements) if p["area"] == r["area"] and p["model"] == r["model"] and close(p["pos"],r["pos"].split(","))]
        if len(matches) != 1:
            errors.append(f"unmatched/ambiguous instance receipt {r}")
        else:
            by_place[matches[0]].append(r)
    verified = outside = native_draws = outside_draws = 0
    copy_owners = {}
    for i,p in enumerate(placements):
        label = f"{p['area']}/{p['unq']} {p['model']}"
        history = by_place[i]
        copies = {number(r,"copy") for r in history if r["event"] == "copy" and number(r,"copy")}
        is_out = p["area"] != scene
        good = len(copies) == 1
        if not good:
            errors.append(f"{label}: {len(copies)} distinct created copies")
        for copy in copies:
            if copy in copy_owners:
                errors.append(f"{label}: copy {copy:#x} also belongs to {copy_owners[copy]}")
                good = False
            copy_owners[copy] = label
        if is_out:
            if not history or any(number(r,"source") or r["authored"] != "1" or r["observed"] != "0" for r in history):
                errors.append(f"{label}: not demonstrably unvisited authored copy")
                good = False
            outside += int(good)
        if good:
            verified += 1
        for frame in frames:
            sample = [r for r in draws if int(r["f"]) == frame and r["model"] == p["model"] and close(p["pos"],r["pos"].split(","))]
            if not sample:
                continue  # optical culling is legitimate; report coverage separately
            ids = {number(r,"instance") for r in sample}
            pairs = {(int(r["mesh"]),int(r["material"])) for r in sample}
            observed = {number(r,"source") for r in history if int(r["f"]) <= frame and r["event"] == "observe" and number(r,"source")}
            if len(ids) != 1 or pairs != PAIRS:
                errors.append(f"{label} f{frame}: duplicate producer or incomplete mesh/material set")
            elif is_out and ids == copies:
                outside_draws += 1
            elif not is_out and ids <= observed:
                native_draws += 1
            else:
                errors.append(f"{label} f{frame}: source precedence failed, draw={ids} native={observed} copies={copies}")
    for r in draws:
        if not any(p["model"] == r["model"] and close(p["pos"], r["pos"].split(",")) for p in placements):
            errors.append(f"unmatched draw {r}")
    identity_passed=not errors
    if not native_draws:
        errors.append("no sampled native precedence")
    if not outside_draws:
        errors.append("no sampled unvisited copy draw")
    # Do not pretend that copy creation or culling proves visible continuity.
    return dict(passed=not errors, identity_passed=identity_passed, errors=errors, expected=len(placements), verified=verified,
                unvisited_copies=outside, native_draw_samples=native_draws,
                unvisited_draw_samples=outside_draws, producer_coverage_pending=not(native_draws and outside_draws),visual_review_pending=True)


def texture_payload(row, prefix=""):
    if number(row,prefix+"payload") not in (1,2) or number(row,prefix+"ops") <= 0:
        return None
    addr,size,fmt = (number(row,prefix+k) for k in ("addr","size","fmt"))
    return (addr,size,fmt&255) if addr and size&65535 and size>>16 else None


def texture_audit(result, guest):
    errors = base_errors(result, guest)
    if result.get("render_options", {}).get("ALBW_DVR_TREE_BIND_TRACE") != "1":
        errors.append("texture probe was not enabled")
    common = None
    bindings = {}
    draws = defaultdict(set)
    samples = 0
    verified_draws = defaultdict(set)
    for line in result.get("tree_texture_receipts", []):
        tag,r = receipt(line)
        if tag == "DVR_TREE_COMMON":
            common = r
            # A new course common load ends the previous provenance lifetime.
            bindings.clear()
            continue
        if tag not in ("DVR_TREE_TEX_BIND","DVR_TREE_TEX_DRAW") or r["model"] not in REGULAR:
            errors.append("unexpected texture receipt: " + line)
            continue
        model = r["model"]
        key = model, number(r,"res"), int(r["material"]), int(r["unit"])
        if tag == "DVR_TREE_TEX_BIND":
            bindings[key] = (r,common)
            continue
        mat,unit = key[2:]
        wanted = {(0,0):"shadow", (1,0):REGULAR[model], (1,1):REGULAR[model]+"_nrm"}.get((mat,unit))
        draw_key = int(r["f"]),model,number(r,"instance"),int(r["mesh"]),mat
        draws[draw_key].add(unit)
        if not wanted or r["wanted"] != wanted:
            errors.append("unexpected original slot: " + line)
            continue
        match = bindings.get(key)
        if match is None:
            errors.append("no binding in current common lifetime: " + line)
            continue
        bound,loaded = match
        # The exact external references are present in the verified common
        # files. A different source requires independent evidence of equivalence.
        common_path = "fld_u_Common.bch" if model == "TreeDark" else ("fld_u_Common.bch" if loaded and loaded["path"].endswith("fld_u_Common.bch") else "fld_o_Common.bch")
        if not loaded or loaded is not common or not loaded["path"].endswith(common_path) or \
           not number(bound,"file") or not number(bound,"hdr") or \
           (number(bound,"file"),number(bound,"hdr")) != (number(loaded,"file"),number(loaded,"hdr")) or \
           bound["wanted"] != wanted or bound["actual"] != wanted or not number(r,"tex") or number(bound,"tex") != number(r,"tex"):
            errors.append("external resource/slot provenance not established: " + line)
            continue
        if not number(r,"state") or not number(r,"mat") or number(r,"mat") != number(r,"canonical"):
            errors.append("actual producer material/state not verified: " + line)
            continue
        # The per-instance unit CALL follows the material block and can
        # override its stale cache. Never accept an unresolved later CALL.
        effective = texture_payload(r,"unit_" if number(r,"unit_blob") else "")
        source = texture_payload(bound)
        if source is None or source[1:] != ORIGINAL_TEXTURE_LAYOUT[wanted]:
            errors.append("bound texture dimensions/format differ from the original common BCH: " + line)
            continue
        if effective != source:
            errors.append("effective producer texture differs from source texture: " + line)
            continue
        samples += 1
        verified_draws[draw_key].add(unit)
    for (frame,model,instance,mesh,mat),units in draws.items():
        if (mesh,mat) not in PAIRS or units != ({0} if mat == 0 else {0,1}):
            errors.append(f"incomplete texture slots for {model}/{instance:#x} f{frame} mesh {mesh}")
    original_draws = [r for r in records(result,"tree_draw_receipts") if r["model"] in REGULAR]
    expected_draws = {(int(r["f"]),r["model"],number(r,"instance"),int(r["mesh"]),int(r["material"]))
                      for r in original_draws}
    if set(draws) != expected_draws or not expected_draws:
        errors.append("texture receipts do not cover all sampled regular-tree mesh producers")
    # Only attribute a producer role to an exact recorded instance at the
    # same original position. Samples without a role remain unclassified.
    roles = defaultdict(set)
    events = records(result,"tree_instance_receipts")
    stage_starts = [int(r["f"]) for r in records(result,"authored_stage_receipts") if r["areas"]=="1"]
    for d in original_draws:
        f,model,instance = int(d["f"]),d["model"],number(d,"instance")
        if not all(verified_draws[(f,model,instance,mesh,mat)] == ({0} if mat==0 else {0,1}) for mesh,mat in PAIRS):
            continue
        starts = [s for s in stage_starts if s<=f]
        if not starts:
            continue
        for r in events:
            if max(starts)-1<=int(r["f"])<=f and r["model"]==model and close(r["pos"].split(","),d["pos"].split(",")):
                if r["event"]=="observe" and instance and number(r,"source")==instance:
                    roles[model].add("native")
                if r["event"]=="copy" and instance and number(r,"copy")==instance:
                    roles[model].add("resident")
    return dict(passed=not errors, errors=errors, verified_texture_samples=samples, mesh_samples=len(draws),
                verified_roles={model:sorted(role) for model,role in roles.items()},visual_coverage_pending=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("mode", choices=("placements","textures"))
    ap.add_argument("results", nargs="+", type=Path)
    ap.add_argument("--guest-sha256", required=True)
    ap.add_argument("--rom", type=Path)
    ap.add_argument("--require-model", choices=tuple(REGULAR), action="append", default=[],
                    help="Textures: require both native and resident producer evidence for this model")
    args = ap.parse_args()
    if not re.fullmatch(r"[0-9a-fA-F]{64}",args.guest_sha256):
        ap.error("expected sealed guest SHA256")
    guest = args.guest_sha256.lower()
    if args.mode == "placements":
        from dvr_tree_authored_audit import ROM
        expected,registered = exact_positions(args.rom or ROM)
    output = []
    results = [json.loads(p.read_text()) for p in args.results]
    for path,result in zip(args.results,results):
        audit = placement_audit(result,expected,registered,guest) if args.mode == "placements" else texture_audit(result,guest)
        output.append(dict(result=str(path),**audit))
    same_fixture = all(r.get("save_fixture") == results[0].get("save_fixture") for r in results)
    full_placement_pair = args.mode != "placements" or (len(results) == 2 and {r.get("scene") for r in results} == {"FieldLight11","FieldDark18"})
    roles = defaultdict(set)
    for r in output:
        for model,observed in r.get("verified_roles",{}).items():
            roles[model].update(observed)
    missing_roles = {model:sorted({"native","resident"}-roles[model]) for model in args.require_model if roles[model]!={"native","resident"}}
    passed = all(r["passed"] for r in output) and same_fixture and full_placement_pair and not missing_roles
    print(json.dumps(dict(passed=passed,same_fixture=same_fixture,full_placement_pair=full_placement_pair,missing_roles=missing_roles,results=output),indent=2))
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
