"""Validate actual native camera adaptation traces from an isolated run."""
import math


def camera_receipt(log, user_degrees, start, capture, require_dialogue=False):
    user = math.radians(user_degrees)
    rows = []
    errors = []
    for line in log.splitlines():
        if not line.startswith("DVR_CAMERA_ADAPT: "):
            continue
        try:
            fields = dict(x.split("=", 1) for x in line.split()[1:])
            row = {k: int(fields[k]) for k in
                   ("f", "player", "action", "follow", "active", "blend", "dialogue")}
            row.update({k: float(fields[k]) for k in
                        ("y", "anchor_y", "authored", "field", "user", "applied", "roll", "pivot_error_m")})
        except (ValueError, KeyError):
            errors.append("malformed_camera_trace")
            continue
        if start <= row["f"] <= capture:
            rows.append(row)

    valid = [r for r in rows if r["player"] == 1]
    follow = [r for r in valid if r["action"] >= 0 and r["field"] > .01]
    if not valid or valid[-1]["f"] < capture - 120:
        errors.append("player_camera_not_observed_at_capture")
    if not follow:
        errors.append("native_follow_camera_unverified")
    if any(a["f"] >= b["f"] for a, b in zip(rows, rows[1:])):
        errors.append("nonmonotonic_camera_trace")
    pivot_errors = []
    adapted = []
    dialogue = []
    for r in valid:
        if not all(math.isfinite(r[k]) for k in
                   ("y", "anchor_y", "authored", "field", "user", "applied", "roll", "pivot_error_m")):
            errors.append("nonfinite_player_camera")
            continue
        pivot_errors.append(r["pivot_error_m"])
        if not 0 <= r["pivot_error_m"] <= .0001:
            errors.append("player_height_pivot_drift")
        if abs(r["user"] - user) > .000002:
            errors.append("wrong_user_pitch")
        a, b = r["authored"], r["field"]
        expected = user
        if r["dialogue"] and .01 < b < math.pi / 2 - .01 and abs(r["roll"]) <= .01 and 0 <= a <= math.pi / 2:
            expected *= a / b if a <= b else (math.pi / 2 - a) / (math.pi / 2 - b)
            if abs(a-b) > .01:
                dialogue.append(r)
                if abs(expected-user) > .001:
                    adapted.append(r)
        if abs(r["applied"]-expected) > .00002:
            errors.append("dialogue_pitch_mismatch")
    if require_dialogue:
        if not any(r["action"] == 0x91 for r in dialogue):
            errors.append("actual_authored_talk_camera_not_observed")
        if abs(user) > .001 and not adapted:
            errors.append("nondefault_dialogue_adaptation_not_observed")
    # Native stereo dump counts submissions, while camera traces count
    # platform frames. Keep the actual nearby trace row for pixel review;
    # do not claim exact framebuffer lineage from a frame number alone.
    capture_camera = rows[-1] if rows and rows[-1]["f"] >= capture-1 else None
    return {"frames": len(rows), "valid_player_frames": len(valid),
            "native_follow_frames": len(follow), "authored_dialogue_frames": len(dialogue),
            "adapted_dialogue_frames": len(adapted),
            "first_frame": rows[0]["f"] if rows else None,
            "last_frame": rows[-1]["f"] if rows else None,
            "capture_camera_nearby": capture_camera,
            "max_pivot_error_m": max(pivot_errors, default=None),
            "dialogue_entered": any(not a["dialogue"] and b["dialogue"] for a,b in zip(rows,rows[1:])),
            "dialogue_exited": any(a["dialogue"] and not b["dialogue"] for a,b in zip(rows,rows[1:])),
            "require_dialogue": require_dialogue, "failures": sorted(set(errors))}
