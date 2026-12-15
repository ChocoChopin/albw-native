"""Host-only fixture dispatch, strict receipts, and private evidence archive."""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
import dvr_desktop_compat as compat
import dvr_scene_sweep as sweep


def selection_env(name,guest="a"*64,receipt="1234"):
    return {compat.SELECTOR:name,compat.SELECTOR+"_GUEST":guest,
            compat.SELECTOR+"_RECEIPT":receipt,"DVR_SWEEP_ACCEPTANCE":"1"}


def draw(frame,model,mesh,material,instance,pos="0,0,0"):
    return f"DVR_SWEEP_DRAW: f={frame} model={model} mesh={mesh} material={material} instance={instance} pos={pos} up=0,1,0"


def route(case):
    c,r,p=case["course"],case["room"],case["point"]
    lines=[f"route: scene: course {c} (Course) scene {r} point {p} transition 0: requested"]
    crossing=len(case["areas"])>1
    localized="position_warp" in case
    frames=(3541,3715,3886,4045,4197) if crossing else (3541,3711,4197) if localized else (3541,4197)
    if case.get("camera_proof"):frames=(*frames,4199)
    areas=(32,26,32,26,26) if crossing else (r-1,)*len(frames)
    for f,s in zip(frames,areas):
        pos=" ".join(map(str,case["position_warp"] if localized and f!=3541 else case.get("entry_position",(1.5,0,2))))
        if localized and f==3711:
            lines.append("route: warp to "+" ".join(f"{x:.2f}" for x in case["position_warp"]))
        lines.extend((f"route: f={f} course {c} scene {s} (file {s+1})",
                      f"route: f={f} pos {pos}"))
        if case.get("camera_proof"):
            lines.append(f"DVR_COMPAT_CAMERA: f={f} valid=1 controller=00000056 follow=2 active=2 action=0 on_follow=1 blending=0 elevation=0.7 text_recent=0")
    if crossing:
        for f,a,b in ((3588,32,26),(3741,26,32),(3917,32,26)):
            lines.append(f"perf: area 0:{a}->0:{b} f={f}")
    lines.append("route: quit at f=4261")
    return lines


def positive(name):
    case=compat.CASES[name]
    lines=route(case)
    if case["resident"]:
        lines.append(f"DVR_WORLD_RESIDENCY: f=3540 course=0 scene={case['areas'][0]} resident=37 wanted=37 visible_candidates=35 arena_mib=10")
    for f,s in zip(case["probes"],case["phases"]):
        if case["kind"]=="sign":
            lines.append(draw(f,"fld_o_2C",0,0,"0x42"))
            if s!=26 and not case["resident"]:continue
            for i,half in enumerate(compat.HALVES,1):
                source,copy=f"0x1{i}",f"0x2{i}"
                ident=source if s==26 else copy
                lines.append(draw(f,half,0,0,ident,"10.5000,3.0000,52.0000"))
                lines.append(f"DVR_SIGN_TEX_DRAW: f={f} model={half} res=0x71 mesh=0 material=0 instance={ident} unit=0 wanted=Signboard tex=0x72 mat=0x73 canonical=0x73 state=0x74 blob=0x75 payload=1 ops=1 addr=0x76 size=0x800040 fmt=0x20d unit_blob=0 unit_payload=0 unit_ops=0 unit_addr=0 unit_size=0 unit_fmt=0")
                if case["resident"]:
                    event="observe" if s==26 else "resident"
                    lines.append(f"DVR_SIGN_SCENERY: f={f} event={event} course=0 scene=26 unq=54 profile=277 model={half} source={source} copy={copy} enabled=1 added=1 allowed=1 pos=10.5,3,52 current_scene={s} epoch=1 native_submitted={int(s==26)} flags_valid=1")
        elif case["kind"]=="player":
            pos=",".join(map(str,case["entry_position"]))
            lines.append(draw(f,"Link_model",0,4,"0x44",pos))
            if case["resident"]:
                lines.extend((
                    f"DVR_WORLD_VISUAL_PLAYER_FRAME: f={f} data=00000050 data_valid=1 actor=00000051 actor_valid=1 handle=00000052 controller=00000056 controller_valid=1 primary=00000044 secondary=00000045",
                    f"DVR_WORLD_VISUAL_PLAYER_SLOT: f={f} slot=0 model=00000044 model_valid=1 owner=00000053 owner_valid=1 pair0=00000054 pair1=00000052 handle_match=1 node=00000055 node_valid=1 node_model=00000044 dead=0 registered=1 enabled=1 flags=00000000 previous_passes=7f",
                    f"DVR_WORLD_VISUAL_PLAYER: f={f} data=00000050 actor=00000051 handle=00000052 owner=00000053 pair0=00000054 pair1=00000052 model=00000044 name=Link_model native_ok=1 native_flags=00000000 native_passes=7f optical_flags=00000000 optical_passes=7f optical_rejected=0 added=6 resident=-1 pass=0",
                    f"DVR_WORLD_VISUAL_QUEUE: f={f} name=Link_model model=00000044 pass=0 before=20 after=26 cap=4096 primary=6 secondary=0 primary_only=6 secondary_only=0 shared=0 unknown=0 duplicate=0 primary_missing=0 secondary_missing=0 saturated=0",
                ))
        else:
            pos=",".join(map(str,case.get("target_position",(0,0,0))))
            lines.append(draw(f,case["model"],case["mesh"],case["material"],"0x44",pos))
            if case["resident"]:
                count=case.get("target_mesh_count",12)
                lines.append(f"DVR_WORLD_COVERAGE: f={f} area={case['target']} owner=00000044 added={count} expected={count} passes=7f flags=0000 complete=1 slots={2*count} pair_proof=1")
                if case.get("camera_proof"):
                    lines.append(f"DVR_WORLD_PAIR_CHECK: f={f} name={case['model']} model=00000044 pass=1 added={count} primary={count} secondary={count} reason=complete descriptor=-1")
    if case["kind"]=="sign" and case["resident"]:
        lines.append("DVR_SIGN_RESOURCE: f=3590 model=Signboard_Upper profile=277 bytes=22564 owned=0x50 holder=0x51 bound=1")
    if case["kind"]=="foliage" and case["resident"] and not case["legacy"]:
        lines.append(f"DVR_TREE_{case['rule']}_RESTORE: area={case['target']} model={case['model']} mesh={case['mesh']} restored={case['count']} expected={case['count']}")
    if case["kind"]=="foliage" and case["resident"] and "position_warp" in case:
        policy=1025+(16 if case["rule"]=="SOURCE_ONLY" else 32)*int(case["legacy"])
        lines.append(f"DVR_WORLD_ASSET: f=3400 area={case['target']} source=rom cached_mib=1 policy={policy}")
        if case["target"]=="FieldLight9":
            other,expected=("CROWN",224) if case["rule"]=="SOURCE_ONLY" else ("SOURCE_ONLY",48)
            lines.append(f"DVR_TREE_{other}_RESTORE: area={case['target']} model={case['model']} mesh={case['mesh']} restored={expected} expected={expected}")
    return "\n".join(lines)+"\n"


class Receipts(unittest.TestCase):
    def test_all_cells_positive(self):
        for name,case in compat.CASES.items():
            with self.subTest(name=name):
                self.assertFalse(compat.recognize(case,positive(name),0)["failures"])

    def test_dispatch_isolated(self):
        for name in compat.CASES:
            env=selection_env(name)
            _,case,_,_=compat.selection(env)
            env.update(ALBW_DVR_NATIVE_STEREO="0",ALBW_DVR_VR="1",ALBW_DVR_RING="bad",
                       ALBW_DVR_FRAME_TRACE="1",ALBW_DVR_SWEEP_CAMERA="1,2,3",ALBW_SPEED="100")
            actual=compat.render_environment(case,env,"private-profile","private-capture")
            self.assertEqual(actual["ALBW_DVR_FULL_COURSE"],str(int(case["resident"])))
            self.assertEqual(actual["ALBW_SPEED"],"0:3300")
            self.assertEqual(actual["ALBW_ROUTE"],case["route"])
            self.assertEqual(actual["ALBW_SHOT"],",".join(str(f+1) for f in case["probes"]))
            self.assertEqual(actual.get("ALBW_DVR_VISUAL_FRAMES"),"4199:4199" if case["resident"] and (case["kind"]=="player" or case.get("camera_proof")) else None)
            self.assertEqual(actual.get("ALBW_DVR_COMPAT_CAMERA_TRACE"),"1" if case.get("camera_proof") else None)
            for forbidden in ("ALBW_DVR_NATIVE_STEREO","ALBW_DVR_VR","ALBW_DVR_RING",
                              "ALBW_DVR_FRAME_TRACE","ALBW_DVR_SWEEP_CAMERA","ALBW_DVR_NATIVE_DUMP_AT"):
                self.assertNotIn(forbidden,actual)
            for other in ("DVR_SWEEP_BENCHMARK","DVR_SWEEP_LATENCY_TRACE","DVR_SWEEP_TRANSITION_ROUTE","DVR_SWEEP_ALBW_DVR_VR"):
                with self.assertRaises(ValueError):compat.selection(dict(env,**{other:"1"}))
        for bad in ("bad-case",*compat.BLOCKED):
            with self.assertRaises(ValueError):compat.selection(selection_env(bad))
        with self.assertRaises(ValueError):compat.selection(selection_env("house-local","bogus"))
        with mock.patch.dict(os.environ,{},clear=True), mock.patch.object(sweep,"run_main",return_value=7) as old:
            self.assertEqual(sweep.main(),7);old.assert_called_once()
        with mock.patch.dict(os.environ,selection_env("house-local"),clear=True), mock.patch.object(compat,"run",return_value=8) as new, mock.patch.object(sweep,"run_main") as old:
            self.assertEqual(sweep.main(),8);new.assert_called_once();old.assert_not_called()

    def test_sign_fail_closed(self):
        name="house-resident";case=compat.CASES[name];log=positive(name)
        mutations=(
            ("wanted=Signboard","wanted=SignboardRental","sign_texture_"),
            ("unit_ops=0","unit_ops=-2","sign_texture_"),
            ("fmt=0x20d","fmt=0x30d","sign_texture_"),
            ("size=0x800040","size=0x400040","sign_texture_"),
            ("ops=1 addr=0x76","ops=0 addr=0x76","sign_texture_"),
            ("profile=277 model=Signboard_Upper","profile=278 model=Signboard_Upper","wrong_sign_profile_"),
            ("event=resident","event=state","sign_owner_"),
            ("native_submitted=0","native_submitted=1","sign_owner_"),
            ("bound=1","bound=0","sign_owned_dictionary"),
            ("f=3741","f=3887","phase_3800"),
            ("point 5 transition","point 3 transition","initial_warp"),
            ("route: quit at f=4261","route: quit at f=4260","clean_exit"),
            ("route: f=4197 pos","route: f=4198 pos","route_scene_position"),
        )
        for a,b,want in mutations:
            with self.subTest(a=a):
                errors=compat.recognize(case,log.replace(a,b),0)["failures"]
                self.assertTrue(any(e.startswith(want) for e in errors),errors)
        dup=draw(4199,compat.HALVES[0],0,0,"0x99","10.5,3,52")
        self.assertIn("sign_draw_Signboard_Upper_4199",compat.recognize(case,log+dup+"\n",0)["failures"])
        self.assertIn("unexpected_stereo_or_vr_camera",compat.recognize(case,log+"DVR_NATIVE_STEREO: frame=4200 pairs=4200 missing=0\n",0)["failures"])
        self.assertIn("clean_exit",compat.recognize(case,log,124)["failures"])
        # An off-area snapshot without a corresponding actual draw is not a pass.
        missing="\n".join(l for l in log.splitlines() if not ("f=3800 model=Signboard_Upper" in l and l.startswith("DVR_SWEEP_DRAW:")))
        self.assertIn("sign_draw_Signboard_Upper_3800",compat.recognize(case,missing,0)["failures"])

    def test_foliage_and_indoor_fail_closed(self):
        name="crown9-resident";case=compat.CASES[name];log=positive(name)
        for a,b,want in (("restored=224","restored=48","restore_control"),
                         ("owner=00000044","owner=00000045","resident_owner_4199"),
                         ("complete=1","complete=0","resident_owner_4199"),
                         ("resident=37","resident=0","residency_control"),
                         ("mesh=0 material=0","mesh=1 material=0","target_mesh_4199")):
            with self.subTest(a=a):
                self.assertIn(want,compat.recognize(case,log.replace(a,b),0)["failures"])
        low=draw(4199,case["model"]+"_low",0,0,"0x55")
        self.assertIn("duplicate_low_4199",compat.recognize(case,log+low+"\n",0)["failures"])
        self.assertIn("restore_control",compat.recognize(compat.CASES["crown9-legacy"],log,0)["failures"])
        case=compat.CASES["indoor12-p0"]
        self.assertIn("target_mesh_4199",compat.recognize(case,positive("indoor12-p0").replace("material=3","material=5"),0)["failures"])

    def test_house_and_downhill_exact_location(self):
        for name in ("house-p5-local","house-p5-resident","downhill-p9-local","downhill-p9-resident","downhill-p8-local","downhill-p8-resident"):
            with self.subTest(name=name):
                case=compat.CASES[name]
                log=positive(name)
                self.assertFalse(compat.recognize(case,log,0)["failures"])
                pos=" ".join(map(str,case["entry_position"]))
                self.assertIn("authored_entry_position",compat.recognize(case,log.replace("pos "+pos,"pos 14.354 0.0 60.947"),0)["failures"])
                if case["kind"]=="sign":
                    missing="\n".join(l for l in log.splitlines() if not (l.startswith("DVR_SWEEP_DRAW:") and "model=Signboard_Lower" in l))
                    self.assertIn("sign_draw_Signboard_Lower_4199",compat.recognize(case,missing,0)["failures"])

    def test_localized_seams_fail_closed(self):
        for base in ("seam16-close","seam23-close","roots9-close","crown9-south","crown9-north"):
            with self.subTest(base=base):
                name=base+"-resident";case=compat.CASES[name];log=positive(name)
                legacy=compat.CASES[base+"-legacy"]
                self.assertEqual(case["route"],legacy["route"])
                self.assertEqual(case["cluster_bounds"],legacy["cluster_bounds"])
                self.assertFalse(compat.recognize(case,log,0)["failures"])
                warp="route: warp to "+" ".join(f"{x:.2f}" for x in case["position_warp"])
                pos=" ".join(map(str,case["position_warp"]))
                count=case["target_mesh_count"]
                for a,b,want in ((warp,warp+" (no player)","position_warp_control"),
                                 (warp,warp+"\n"+warp,"position_warp_control"),
                                 ("f=3711 pos "+pos,"f=3711 pos 999 0 999","localized_settled_position"),
                                 ("f=3711 course","f=3712 course","localized_checkpoints"),
                                 ("pair_proof=1","pair_proof=0","paired_coverage_4199"),
                                 (f"slots={2*count}",f"slots={2*count+1}","paired_coverage_4199"),
                                 (f"added={count} expected={count}",f"added={count-1} expected={count-1}","paired_coverage_4199"),
                                 ("policy=1025","policy=1041","target_asset_policy"),
                                 ("source=rom","source=resident","target_asset_policy"),
                                 ("pos="+",".join(map(str,case["target_position"])),"pos=1,0,1","target_authored_position_4199")):
                    self.assertIn(want,compat.recognize(case,log.replace(a,b),0)["failures"])
                if case["target"]=="FieldLight9":
                    other="CROWN" if case["rule"]=="SOURCE_ONLY" else "SOURCE_ONLY"
                    missing="\n".join(l for l in log.splitlines() if not l.startswith("DVR_TREE_"+other+"_RESTORE:"))
                    self.assertIn("other_restore_unchanged",compat.recognize(case,missing,0)["failures"])
        case=compat.CASES["house-p5-local"]
        self.assertIn("position_warp_control",compat.recognize(case,positive("house-p5-local")+"route: warp to 1.00 0.00 2.00\n",0)["failures"])

    def test_downhill_body_and_native_owner(self):
        case=compat.CASES["downhill-p8-resident"];log=positive("downhill-p8-resident")
        mutations=(
            ("model=Link_model mesh=0 material=4","model=Link_model_sl mesh=0 material=0","player_body_4199"),
            ("pos=23.25,-3.0,110.0","pos=23.25,-3.0,109.0","player_body_position_4199"),
            ("controller_valid=1","controller_valid=0","player_live_owner_4199"),
            ("controller=00000056","controller=00000000","player_live_owner_4199"),
            ("pair1=00000052","pair1=00000053","player_live_owner_4199"),
            ("handle_match=1","handle_match=0","player_live_owner_4199"),
            ("node_model=00000044","node_model=00000045","player_live_owner_4199"),
            ("registered=1","registered=0","player_live_owner_4199"),
            ("native_ok=1","native_ok=0","player_live_owner_4199"),
            ("optical_rejected=0","optical_rejected=1","player_live_owner_4199"),
            ("added=6 resident=-1","added=0 resident=-1","player_live_owner_4199"),
            ("resident=-1 pass=0","resident=1 pass=1","player_live_owner_4199"),
            ("before=20 after=26","before=20 after=25","player_queued_body_4199"),
        )
        for a,b,want in mutations:
            with self.subTest(a=a):
                self.assertIn(want,compat.recognize(case,log.replace(a,b),0)["failures"])
        dup=draw(4199,"Link_model",0,4,"0x99","23.25,-3.0,110.0")
        self.assertIn("player_body_4199",compat.recognize(case,log+dup+"\n",0)["failures"])

    def test_clear_follow_proof(self):
        for base in ("seam16-close","crown9-south","crown9-north"):
            name=base+"-clear-resident";case=compat.CASES[name];log=positive(name)
            self.assertEqual(case["route"],compat.CASES[base+"-clear-legacy"]["route"])
            self.assertFalse(compat.recognize(case,log,0)["failures"])
            last=next(l for l in log.splitlines() if l.startswith("DVR_COMPAT_CAMERA: f=4199 "))
            for a,b in (("valid=1","valid=0"),("controller=00000056","controller=00000000"),
                        ("active=2","active=3"),("action=0","action=145"),
                        ("on_follow=1","on_follow=0"),("blending=0","blending=1"),
                        ("text_recent=0","text_recent=1")):
                self.assertIn("clear_follow_camera_4199",compat.recognize(case,log.replace(last,last.replace(a,b)),0)["failures"])
            for bad in (log.replace(last+"\n",""),log+last+"\n"):
                self.assertIn("camera_checkpoints",compat.recognize(case,bad,0)["failures"])
            check=next(l for l in log.splitlines() if l.startswith("DVR_WORLD_PAIR_CHECK: "))
            for bad in (log.replace(check+"\n",""),log+check+"\n",log.replace("reason=complete descriptor=-1","reason=node_masked descriptor=5")):
                self.assertIn("pair_check_4199",compat.recognize(case,bad,0)["failures"])
            wrong_pose=log.replace("f=4199 pos "+" ".join(map(str,case["position_warp"])),"f=4199 pos 999 0 999")
            self.assertIn("localized_settled_position",compat.recognize(case,wrong_pose,0)["failures"])
        self.assertEqual(compat.CASES["seam16-close-resident"]["point"],10)
        self.assertEqual(compat.CASES["seam16-close-clear-resident"]["point"],1)
        self.assertEqual(compat.CASES["crown9-south-local"]["position_warp"],(-67,0,-43))
        self.assertEqual(compat.CASES["crown9-south-clear-local"]["position_warp"],(-67,0,-43.4))


def ppm(path,w,h):
    raw=(bytes(range(24))*((w*h*3+23)//24))[:w*h*3]
    path.write_bytes(f"P6\n{w} {h}\n255\n".encode()+raw)


class Archive(unittest.TestCase):
    def test_private_run_and_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);stage=root/"stage";stage.mkdir()
            for n in ("ALBW.exe","albw","albw.ssmap","SDL3.dll"):
                (stage/n).write_bytes(b"host test only DVR_SWEEP_DRAW: DVR_SIGN_TEX_DRAW DVR_SIGN_RESOURCE:")
            package={p.name:sweep.digest(p) for p in stage.iterdir()}
            (stage/"SHA256SUMS").write_text("".join(f"{h}  {n}\n" for n,h in package.items()))
            sealed_package=dict(package)
            for n in ("diorama_native_game.exe","dvr_gl_ring.dll","openxr_loader.dll"):
                (stage/n).write_bytes(b"sealed host companion, never launched")
                sealed_package[n]=sweep.digest(stage/n)
            (stage/"build-provenance.json").write_text(json.dumps(dict(receipt="1234",state="compiled",package=sealed_package,git={})))
            source=root/"native-resident-acceptance-data"
            layout=source/"config/albw-port/layout.cfg";layout.parent.mkdir(parents=True);layout.write_text("volume 50\n")
            save=source/"share/albw-port/save";(save/"savedata").mkdir(parents=True)
            (save/"savedata.format").write_text("test")
            (save/"savedata/SaveCommon.bin").write_bytes(b"test")
            rom=root/"original.cci";rom.write_bytes(b"test")
            case=compat.CASES["house-local"];log=positive("house-local")
            inv={"scenes":[dict(scene=case["scene"],course_id=0,room=33,debug_warpable=True,
                                entries=[dict(point=5,position=[14.5,0,-30],flags=[0,0,0,0])])]}
            def fake_process(command,cwd,env,**kwargs):
                self.assertNotEqual(Path(command[0]).parent,stage)
                self.assertEqual({p.name for p in Path(command[0]).parent.iterdir()},set(package))
                self.assertNotEqual(Path(env["ALBW_DATA_DIR"]),source)
                self.assertNotIn("ALBW_DVR_NATIVE_STEREO",env)
                shots=[]
                for f in case["probes"]:
                    for screen,w in (("top",427),("bottom",320)):
                        p=cwd/f"shot_{f+1}_{screen}.ppm";ppm(p,w,240)
                        shots.append(f"plat: wrote {p}")
                (cwd/"albw.log").write_text(log+"\n".join(shots)+"\n")
                return mock.Mock(wait=mock.Mock(return_value=0))
            with mock.patch.dict(os.environ,selection_env("house-local",package["albw"]),clear=True), \
                 mock.patch.object(sweep,"ROOT",root),mock.patch.object(sweep,"STAGE",stage), \
                 mock.patch.object(sweep,"ROM",rom),mock.patch.object(sweep,"catalog",return_value=inv), \
                 mock.patch.object(compat.subprocess,"Popen",side_effect=fake_process) as launch:
                (stage/"dvr_gl_ring.dll").write_bytes(b"wrong")
                with self.assertRaisesRegex(SystemExit,"sealed identity differs"):compat.run(sweep,[])
                launch.assert_not_called()
                (stage/"dvr_gl_ring.dll").write_bytes(b"sealed host companion, never launched")
                self.assertEqual(compat.run(sweep,[]),0)
                launch.assert_called_once()
                with self.assertRaises(FileExistsError):compat.run(sweep,[])
                launch.assert_called_once()
            evidence=next((root/"native-dev-builds/desktop-compat-evidence").iterdir())
            r=json.loads((evidence/"result.json").read_text())
            self.assertEqual(r["status"],"producer_pass_visual_pending")
            self.assertEqual(r["visual_review"],"pending manual review")
            self.assertFalse(r["timing_equivalent"])
            self.assertEqual(len(r["images"]),8)
            self.assertIn("scratch-albw.log",r["archive_sha256"])
            self.assertIn("build-provenance.json",r["archive_sha256"])
            self.assertEqual(r["build"],package)
            for n,digest in r["archive_sha256"].items():self.assertEqual(sweep.digest(evidence/n),digest)
            self.assertEqual(layout.read_text(),"volume 50\n")
            self.assertEqual((save/"savedata/SaveCommon.bin").read_bytes(),b"test")
            self.assertFalse((stage/"albw.log").exists())

    def test_missing_wrong_and_conflicting_archive(self):
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp);scratch=root/"scratch";scratch.mkdir();evidence=root/"evidence";evidence.mkdir()
            profile=root/"profile";profile.mkdir();private=root/"package";private.mkdir()
            case=compat.CASES["indoor12-p0"]
            p=scratch/"shot_4200_top.ppm";ppm(p,400,240)
            im,errors=compat.capture_archive(case,scratch,evidence,"",sweep)
            self.assertIn("missing_shot_4200_bottom.ppm",errors)
            self.assertIn("unexpected_dimensions_shot_4200_top.ppm",errors)
            self.assertIn("unreceipted_shot_4200_top.ppm",errors)
            (scratch/"albw.log").write_text(positive("indoor12-p0"))
            (private/"albw.log").write_text(positive("indoor12-p0").replace("point 0 transition","point 1 transition"))
            _,_,errors=compat.archive_logs(scratch,profile,private,evidence)
            self.assertIn("conflicting_complete_logs",errors)
            with mock.patch.object(compat,"RAW_LOG_CAP",1):
                self.assertEqual(compat.archive_logs(scratch,profile,private,evidence)[2],["raw_log_budget_exceeded"])


if __name__=="__main__":unittest.main(verbosity=2)
