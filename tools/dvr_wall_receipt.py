"""Read-only native source/archive recognition gate for the existing sweep.

Matching an original resource and observing a named shell draw are separate
facts. Neither establishes live placement or primitive admission.
"""
import re

CASES = {
    "wall-source-link": dict(scene="IndoorLight1", course=2, model="idr_Link",
        member="3026b53c", placement=1, mesh=5, material=18, planes=4, triangles=26,
        size=210764, sha="a13cde4fd38637de25b27c6725619aa4dc39fa973c7b27132da18ac49ecc2f66"),
    "wall-source-milk": dict(scene="IndoorDark1", course=3, model="idr_MilkUra",
        member="fd1a6347", placement=3, mesh=6, material=18, planes=5, triangles=32,
        size=277872, sha="c71fb914427486f4aa29907be56310be4625d28de8e3ef2063c165fea82acd48"),
}

def recognize(log, case, frame):
    spec = CASES[case]
    archive_path = "Archive/" + spec["scene"] + ".szs"
    member_path = "World/MapActor/" + spec["model"] + ".bch"
    archives, sources, members, draws, failures = {}, {}, [], set(), []
    active_archive = 0
    def positive_hex(s):
        return bool(re.fullmatch(r"[0-9a-f]{8}", s)) and int(s, 16) > 0
    for n, line in enumerate(log.splitlines()):
        if line.startswith("DVR_SWEEP_DRAW:"):
            m = re.match(r"DVR_SWEEP_DRAW: f=(\d+) model=(\S+) mesh=(\d+) material=(\d+) instance=(0x[0-9a-fA-F]+)", line)
            if m and (int(m[1]), m[2], int(m[3]), int(m[4])) == (frame, spec["model"], spec["mesh"], spec["material"]):
                if int(m[5], 16): draws.add(int(m[5], 16))
            continue
        if not line.startswith(("DVR_WALL_ARCHIVE ", "DVR_WALL_SOURCE ", "DVR_WALL_MEMBER ")):
            continue
        t = dict(p.split("=", 1) for p in line.split()[1:] if "=" in p)
        try:
            if line.startswith("DVR_WALL_ARCHIVE ") and t.get("path") == archive_path:
                g = int(t["generation"])
                if t["observed"] != "1" or g <= 0 or not positive_hex(t["archive"]) or g in archives:
                    failures.append("invalid_archive_receipt")
                else:
                    archives[g] = (n, t)
                    active_archive = g
            elif line.startswith("DVR_WALL_SOURCE ") and t.get("candidate") == spec["scene"] and t.get("verified") == "1":
                g = int(t["generation"])
                if (g <= 0 or int(t["epoch"]) <= 0 or g in sources or t["attached"] != "0" or
                    (t["member"], int(t["placement"]), t["sha256"], int(t["bytes"]), int(t["planes"]), int(t["triangles"])) !=
                    (spec["member"], spec["placement"], spec["sha"], spec["size"], spec["planes"], spec["triangles"]) or
                    not all(positive_hex(t[k]) for k in ("resource", "resfile", "model", "mesh", "material"))):
                    failures.append("invalid_source_receipt")
                else:
                    sources[g] = (n, t)
            elif line.startswith("DVR_WALL_MEMBER ") and t.get("path") == member_path:
                ag, sg = int(t["archive_generation"]), int(t["source_generation"])
                if ag not in archives or sg not in sources:
                    failures.append("unmatched_member_receipt")
                    continue
                ai, a = archives[ag]
                si, s = sources[sg]
                if (t["verified"] != "1" or ag != active_archive or not ai < si < n or not 0 < ag < sg or
                    t["archive"] != a["archive"] or t["resource"] != s["resource"] or
                    t["member"] != spec["member"]):
                    failures.append("invalid_member_lineage")
                else:
                    members.append(dict(archive=a, source=s, member=t))
        except (KeyError, ValueError):
            failures.append("malformed_wall_receipt")
    if not members:
        failures.append("wall_archive_member_unverified")
    if len(draws) != 1:
        failures.append("wall_shell_named_draw_missing_or_ambiguous")
    return dict(status="fail" if failures else "pass", failures=sorted(set(failures)),
                recognized_loads=members, named_shell_draw_instances=sorted(draws),
                frame=frame, live_placement_verified=False, primitive_verified=False,
                scope="Original resource/archive recognition plus independent named shell draw; live resource ownership, authored placement and raster fade remain unverified")
