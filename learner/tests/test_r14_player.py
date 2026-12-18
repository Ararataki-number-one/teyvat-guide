"""R14: no real UAC or game. All file tests use a disposable directory."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import MagicMock, patch

from learner import live_diag, player

NOW=1800000000
def record(ts=NOW, *, health="ok", phase="none", mini="locked", big="pending"):
    return (f"{ts} | fg=1920x1080 | elev=0/1 | backend=wgc health={health} phase={phase} hr=0x80070005"
            f" | roi=1234,5678,240,240 | mini={mini}/0.923/918,641 | big={big}/0.000/0,0"
            " | shown=1,2,3,4 | alt=0 pin=0 clicks=0/0\n").encode()

class Diag(unittest.TestCase):
    def test_warning_is_historical_time_bounded_and_redacted(self):
        denied=record(health="denied",phase="affinity")
        self.assertIn("画面受保护",live_diag._summary(denied+record(),NOW))
        for health,phase,tip in [("elevated_fallback","elevation","权限不一致"),("failed","geometry","采集失败"),
                                 ("denied","gdi_frame","拒绝采集")]:
            result=live_diag._summary(denied+record(health=health,phase=phase),NOW)
            self.assertIn(tip,result);self.assertIn("非当前状态",result)
            for private in ("1920","1234","0.923","80070005","wgc","918","live_diag"):self.assertNotIn(private,result)
        self.assertIn("定位丢失",live_diag._summary(record(mini="lost"),NOW))
        for raw in (denied[:-1],denied+b"extra\n",denied.replace(b"wgc",b"wgc\x1b"),
                    denied.replace(b"1234,5678",b"<script>"),denied.replace(b"denied",b"future"),
                    denied.replace(b"0x80070005",b"0x800700050"),record(ts=NOW+1)+denied,
                    record(ts=NOW-live_diag.MAX_AGE-1,health="failed"),denied*(live_diag.LIMIT//len(denied)+1),record()):
            self.assertEqual(live_diag._summary(raw,NOW),"")
    def test_paths_links_and_no_mutation(self):
        with tempfile.TemporaryDirectory() as tmp:
            base=Path(tmp); directory=base/"TeyvatGuide"; directory.mkdir()
            path=directory/"live_diag.log"; data=record(health="failed")
            path.write_bytes(data);before=path.stat().st_mtime_ns
            self.assertEqual(live_diag._read_local(base),data);self.assertEqual(before,path.stat().st_mtime_ns)
            path.write_bytes(data*(live_diag.LIMIT//len(data)+1));self.assertEqual(live_diag._read_local(base),b"")
            path.unlink(); target=base/"private.txt";target.write_bytes(data)
            os.link(target,path)
            self.assertEqual(live_diag._read_local(base),b"");path.unlink()
            try: path.symlink_to(target)
            except OSError: self.skipTest("OS cannot create test symlink")
            self.assertEqual(live_diag._read_local(base),b"");path.unlink();directory.rmdir()
            directory.symlink_to(base,target_is_directory=True)
            self.assertEqual(live_diag._read_local(base),b"");self.assertEqual(target.read_bytes(),data)

class Starts(unittest.TestCase):
    def setUp(self):
        self.s=player.Source();self.s.series=Path("/tmp/example/series.json")
        self.s.doc={**self.s.doc,"map_sha256":player.SNEZH_SHA};self.s.status[2]=dict(available=True,markable=True,total=1,completed=0,skipped=0,remaining=1)
        self.enterContext(patch.object(player,"discover",return_value=self.s))
        self.enterContext(patch.object(player.core,"default_config",return_value={"auto_mark_mode":"all"}))
        self.a=player.Player()
        self.a.executable=lambda: Path("/tmp/example/TeyvatGuide.exe")
        self.a.make_stop=lambda:None
        self.s.args=MagicMock(side_effect=lambda: ["--demo"] if self.s.demo else ["--series","checked.json","--map","checked.gmap"])
        self.system=self.enterContext(patch.object(player,"os",wraps=player.os));self.system.name="nt"
        self.elev=self.enterContext(patch.object(player,"launch_elevated"))
        self.plain=self.enterContext(patch.object(player.subprocess,"Popen"))
        self.reader=self.enterContext(patch.object(player.live_diag,"last_warning",return_value="摘要"))
        self.enterContext(patch.object(player,"edge_window",return_value=False))
        for proc in (self.elev.return_value,self.plain.return_value):
            proc.wait.side_effect=subprocess.TimeoutExpired("guide",.35);proc.poll.return_value=None
    def test_scope_capabilities(self):
        state=self.a.snapshot();self.assertTrue(state["primary_elevated"]);self.assertEqual(state["diagnostic_warning"],"摘要")
        self.reader.reset_mock(); self.s.doc["map_sha256"]="f"*64
        self.assertFalse(self.a.snapshot()["primary_elevated"])
        self.s.demo=True;state=self.a.snapshot()
        self.assertFalse(state["can_request_elevation"]);self.assertFalse(state["primary_elevated"])
        self.assertEqual(state["diagnostic_warning"],"");self.reader.assert_not_called()
        self.s.demo=False;self.system.name="posix";self.assertFalse(self.a.snapshot()["can_request_elevation"])
    def test_both_launches_pinned_flags_and_no_uac_without_click(self):
        self.a.snapshot();self.elev.assert_not_called();self.plain.assert_not_called()
        self.assertEqual(self.a.auto,"off")
        rev=self.s.revision
        self.a.action(dict(op="start-elevated",revision=rev,part=2))
        cmd=self.elev.call_args.args[0];self.assertEqual(self.elev.call_args.kwargs,dict(executable=cmd[0],cwd=player.ROOT))
        self.assertEqual(Path(cmd[0]).name,"TeyvatGuide.exe");self.assertEqual(cmd[1:5],["--series","checked.json","--map","checked.gmap"])
        self.assertEqual(cmd[cmd.index("--auto-mark-mode")+1],"off")
        self.assertEqual(cmd[cmd.index("--nav-mode")+1],"up_graph")
        self.assertNotIn("--diag-log",cmd);self.assertNotIn("--demo",cmd);self.plain.assert_not_called()
        self.a.clear_launch()
        self.a.action(dict(op="start",revision=rev,part=2))
        self.assertEqual(self.elev.call_count,1);self.assertEqual(self.plain.call_args.args[0],cmd)
        self.assertIs(self.plain.call_args.kwargs["shell"],False)
    def test_no_fallback_and_no_argument_injection_or_demo_elevation(self):
        self.elev.side_effect=ValueError("cancelled")
        rev=self.s.revision
        with self.assertRaises(ValueError): self.a.action(dict(op="start-elevated",revision=rev,part=2,path="other.exe"))
        with self.assertRaises(ValueError): self.a.action(dict(op="start-elevated",revision="stale",part=2))
        self.elev.assert_not_called()
        with self.assertRaisesRegex(ValueError,"cancelled"): self.a.action(dict(op="start-elevated",revision=rev,part=2))
        self.plain.assert_not_called()
        self.s.demo=True
        with self.assertRaises(ValueError): self.a.action(dict(op="start-elevated",revision=rev,part=2))
        self.assertEqual(self.elev.call_count,1);self.a.action(dict(op="start",revision=rev,part=2))
        self.assertIn("--demo",self.plain.call_args.args[0]);self.assertNotIn("--auto-mark-mode",self.plain.call_args.args[0])

if __name__=="__main__": unittest.main()
