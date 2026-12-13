#!/usr/bin/env python3
"""Host-only reference policy for area visual continuity; never launches ALBW.

No native actor or resource pointers cross a stage lifetime. This experiment
does not alter gameplay, the shared renderer, or the accepted fog effect.
"""
from dataclasses import dataclass
from pathlib import Path
from collections import Counter
import argparse
import itertools
import json
import math
import re

from dvr_tree_boundary_audit import load_tiles, REPO


@dataclass(frozen=True)
class VisualKey:
    course: int
    world_lifetime: int  # changes on same-course warp/reset as well as course changes
    scene: int
    generation: int  # captured native stage lifetime, not an address
    authored_id: int  # exact verified stage object UNQ; never inferred from position
    profile: str
    model_slot: int


@dataclass(frozen=True)
class Evidence:
    key: VisualKey
    asset_sha256: str
    world: tuple
    visibility: bytes
    state_epoch: int
    # All of these are positive, independent evidence. A profile name or
    # an actor-list entry alone satisfies none of them.
    observed_visible: bool
    static_profile_verified: bool
    independent_resource: bool
    complete_pose_material_state: bool
    condition_verified: bool


def retainable(s):
    return (s.key.course in (0, 1) and s.key.world_lifetime > 0 and s.key.generation > 0
            and s.key.authored_id >= 0 and s.key.model_slot >= 0
            and re.fullmatch(r'[0-9a-f]{64}', s.asset_sha256) is not None
            and len(s.world) == 12 and all(math.isfinite(x) for x in s.world)
            and bool(s.visibility) and s.observed_visible
            and s.static_profile_verified and s.independent_resource
            and s.complete_pose_material_state and s.condition_verified)


def draw_retained(s, course, world_lifetime, current_generations, state_epoch):
    # Current native generation owns an area even if its model is not in
    # the optical draw queue. Re-entry never resurrects the previous copy.
    return (retainable(s) and course == s.key.course
            and world_lifetime == s.key.world_lifetime
            and s.state_epoch == state_epoch
            and s.key.scene not in current_generations)


def smoothstep(x):
    x = min(1., max(0., x))
    return x*x*(3.-2.*x)


def outside_distance(tile, x, z):
    return math.hypot(max(0., abs(x-tile['x'])-tile['hx']),
                      max(0., abs(z-tile['z'])-tile['hz']))


def mask_alpha(tiles, course, reveals, x, z, feather):
    """Separate optional overlay opacity in world XZ, NOT existing fog alpha.

    Weight each verified resident native-ready area by reveal progress. Max
    combines the continuous fields at shared edges/T-junctions without summing
    opacity or double blending. Current gameplay must have reveal=1. Only a
    host probe; actual fragment world coordinates and compositing are future work.
    """
    if not math.isfinite(feather) or feather <= 0:
        raise ValueError('feather must be finite and positive')
    if not all(math.isfinite(v) for v in (x,z)):
        raise ValueError('nonfinite world sample')
    cover = 0.
    for name, reveal in reveals.items():
        a = tiles[name]
        if a['course'] != course or not math.isfinite(reveal) or not 0 <= reveal <= 1:
            raise ValueError('invalid area reveal')
        cover = max(cover, reveal*(1.-smoothstep(outside_distance(a,x,z)/feather)))
    return 1.-cover


def advance_reveal(ticks, ready, want, current, frames, fade_frames=12):
    """Use real native readiness/retirement evidence, never scene index alone.

    A late load/early teardown is explicitly an unprepared handoff. It cannot
    be concealed by claiming smoothness. Keep gameplay in the current area
    clear, and never intentionally reveal unloaded actors in a remote area.
    """
    if not (isinstance(ticks,int) and isinstance(frames,int) and isinstance(fade_frames,int)
            and 0 <= ticks <= fade_frames and frames >= 0 and fade_frames > 0):
        raise ValueError('invalid handoff state')
    if current:
        return fade_frames, not ready or ticks < fade_frames
    if not ready:
        return 0, ticks > 0
    return (min(fade_frames,ticks+frames) if want else max(0,ticks-frames)), False


ACTOR = re.compile(r'^actor 0x[0-9a-f]+\s+(\S+)\s+[-+0-9.]+\s+[-+0-9.]+\s+[-+0-9.]+$', re.M)


def classify(name):
    # These are audit categories, NOT admission to the runtime whitelist.
    if name.startswith(('Area','Tag','NpcAttention')):
        return 'logic/trigger: no proxy'
    if name == 'PlayerObject' or name.startswith(('Npc','Enemy','ObjLittleBird')):
        return 'dynamic or player: no retention'
    if name.startswith(('MapField','MapVR')):
        return 'terrain: existing owner'
    if name.startswith('Mass') or name == 'MojSignboard':
        return 'existing scenery candidate audit path'
    if name.startswith('Moj'):
        return 'stateful prop: exact resource/state audit required'
    return 'unknown: no retention'


def roster(path):
    names = ACTOR.findall(path.read_text(encoding='utf-8',errors='replace'))
    if not names:
        raise ValueError(f'No actor roster in {path}')
    return dict(count=len(names), profiles=dict(sorted(Counter(names).items())),
                categories=dict(sorted(Counter(classify(n) for n in names).items())),
                new_runtime_admissions=0)


def adjacent_pairs(tiles):
    for (an,a),(bn,b) in itertools.combinations(tiles.items(),2):
        if a['course'] != b['course']:
            continue
        ax,az,ahx,ahz = (a[k] for k in ('x','z','hx','hz'))
        bx,bz,bhx,bhz = (b[k] for k in ('x','z','hx','hz'))
        if abs(ax-bx)==ahx+bhx and min(az+ahz,bz+bhz)>max(az-ahz,bz-bhz):
            yield an,bn,ax+math.copysign(ahx,bx-ax),(max(az-ahz,bz-bhz)+min(az+ahz,bz+bhz))/2,0
        elif abs(az-bz)==ahz+bhz and min(ax+ahx,bx+bhx)>max(ax-ahx,bx-bhx):
            yield an,bn,(max(ax-ahx,bx-bhx)+min(ax+ahx,bx+bhx))/2,az+math.copysign(ahz,bz-az),1


def verify(tiles):
    from dataclasses import replace
    key = VisualKey(0,3,10,1,42,'explicitly-audited-static-example',0)
    s = Evidence(key,'a'*64,(1.,0.,0.,-24.,0.,1.,0.,3.,0.,0.,1.,-51.25),
                 b'\x03',9,True,True,True,True,True)
    assert draw_retained(s,0,3,{9:2},9)
    for change in ('observed_visible','static_profile_verified','independent_resource',
                   'complete_pose_material_state','condition_verified'):
        assert not draw_retained(replace(s,**{change:False}),0,3,{9:2},9)
    assert not draw_retained(s,0,3,{10:2},9)  # native re-entry (new generation)
    assert not draw_retained(s,1,3,{},9)  # course change
    assert not draw_retained(s,0,4,{},9)  # same-course warp/reset
    assert not draw_retained(s,0,3,{},10)  # relevant condition changed
    assert not retainable(replace(s,world=(math.nan,)*12))
    assert not retainable(replace(s,asset_sha256=''))
    seams = 0
    max_jump = 0.
    for a,b,x,z,axis in adjacent_pairs(tiles):
        course=tiles[a]['course']
        for f in (0.,.25,.5,.75,1.):
            # Numerical continuity on both sides of each original shared edge,
            # including unlike-size areas; no per-area mesh boundary snapping.
            reveals={a:1.,b:f}
            for off in (-2.,-.01,0.,.01,2.):
                px,pz=(x+off,z) if axis==0 else (x,z+off)
                assert 0<=mask_alpha(tiles,course,reveals,px,pz,2.)<=1
            p=(x-1e-4,z) if axis==0 else (x,z-1e-4)
            q=(x+1e-4,z) if axis==0 else (x,z+1e-4)
            jump=abs(mask_alpha(tiles,course,reveals,*p,2.)-mask_alpha(tiles,course,reveals,*q,2.))
            max_jump=max(max_jump,jump)
            assert jump < 1e-6
            assert mask_alpha(tiles,course,reveals,tiles[a]['x'],tiles[a]['z'],2.)==0
        # New area must be fully revealed while native-ready before activation;
        # then fade outgoing before its native resource lifetime ends.
        incoming,old=0,12
        for _ in range(12):
            incoming,failed=advance_reveal(incoming,True,True,False,1)
            assert not failed
        assert incoming==12
        incoming,failed=advance_reveal(incoming,True,True,True,1)
        assert not failed and incoming==12
        for _ in range(12):
            old,failed=advance_reveal(old,True,False,False,1)
            assert not failed
        assert old==0
        assert advance_reveal(old,False,False,False,1)==(0,False)
        seams+=1
    assert advance_reveal(0,False,True,True,1)==(12,True)
    assert advance_reveal(12,False,False,False,1)==(0,True)
    assert advance_reveal(0,False,True,False,1)==(0,False)
    return dict(registered_tiles=len(tiles), shared_edges=seams,
                max_numeric_seam_jump=max_jump, verified_fade_frames=12,
                reject_incomplete_evidence=True, detects_unprepared_handoff=True,
                runtime_admissions=0, game_launched=False)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--roster',type=Path,action='append',default=[])
    a=p.parse_args()
    tiles=load_tiles(REPO/'native/runtime/field_areas.h')
    print(json.dumps(dict(policy=verify(tiles),
                          rosters={str(path):roster(path) for path in a.roster}),indent=2))


if __name__=='__main__':main()
