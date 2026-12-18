"""Protocol adversarial tests. Only disposable demo files and in-memory progress."""
from __future__ import annotations
import ctypes
import json
from hashlib import sha256
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import MagicMock, patch
from zipfile import ZipFile

from learner import player
from learner.player_guard import StopSignal, _static_webp
from learner.groute_learner.series_catalog import validate_manifest, read_doc
from learner.tests.test_r4_player import serving, request


class Stub(player.Player):
    """Use actual demo archive keys and thumbnails, but no production database."""
    def __init__(self):
        super().__init__(demo=True)
        self.states = {i:[0,0] for i in self.source.rows}
        self.writes = []
        self.key_override = None

    def query(self, op, n=None, *, expected=None, item=None):
        header = dict(version=1, demo=True, bvid=player.DEMO_BVID)
        def archive(i):
            with ZipFile(self.source.series.parent/self.source.rows[i]["route"]) as z:
                raw = z.read("route.json")
            return self.key_override or sha256(raw).hexdigest(),json.loads(raw)
        if op == "--r4-list-part":
            key,route = archive(n)
            return dict(**header, number=n, route_key=key, items=[
                dict(id=p["id"], ordinal=i+1, kind=p["kind"], sequence=0,
                     state=["pending","completed","skipped"][self.states[n][i]], time=p["t"],
                     thumbnail=p["thumbnail"],has_thumbnail=bool(p["thumbnail"]))
                for i,p in enumerate(route["points"])])
        if op != "--r4-status":
            if expected != archive(n)[0]:
                raise ValueError("route CAS rejected")
            if op == "--r5-set-item":
                self.states[n][item[0]-1]=item[1]
            elif op in ("--r5-reset-part","--r4-mark-part"):
                self.states[n]=[int(op=="--r4-mark-part")]*2
            else:
                raise ValueError("unrecognized option")
            self.writes.append((op,n,item))
        return dict(**header, current=1, parts=[
            dict(number=i, available=True,markable=True,route_key=archive(i)[0],total=2,
                 completed=state.count(1), remaining=2-state.count(1),skipped=state.count(2))
            for i,state in self.states.items()])


class R5Safety(unittest.TestCase):
    def setUp(self):
        root=Path(self.enterContext(tempfile.TemporaryDirectory()))
        demo=root/"demo"
        shutil.copytree(player.core.demo_series().parent,demo)
        self.enterContext(patch.object(player.core,"demo_series",return_value=demo/"series.json"))
        self.enterContext(patch.object(player.core,"default_config",return_value={}))
        self.enterContext(patch.object(player,"discover",side_effect=lambda:player.Source()))
        self.app=Stub()
        self.app.action({"op":"state"})
        self.rev=self.app.source.revision
        self.path=demo/"P02.groute"

    def op(self, op, part=2, **kw):
        return self.app.action(dict(op=op, part=part,revision=self.rev,**kw))

    def receipt(self):
        view=self.op("list")
        return dict(id=view["items"][0]["id"],ticket=view["ticket"])

    def test_webp_authenticated_exact_reference_and_origin(self):
        with serving(self.app) as srv:
            url="/api/thumb"
            code,_,payload=request(srv,dict(op="list",part=2,revision=self.rev))
            self.assertEqual(code,200)
            self.assertNotIn(b".webp",payload)
            self.assertNotIn(b"route_key",payload)
            listing=json.loads(payload)
            data=dict(part=2,revision=self.rev,id=listing["items"][0]["id"],ticket=listing["ticket"])
            code,headers,img=request(srv,data,url=url)
            self.assertEqual((code,headers["Content-Type"],headers["Cache-Control"]),(200,"image/webp","no-store"))
            with ZipFile(self.path) as z:
                self.assertEqual(img,z.read("thumbs/p0001.webp"))
            for bad in ({"Origin":None},{"Origin":"null"},{"X-TG-Session":"bad"},
                        {"Sec-Fetch-Site":"cross-site"},{"Host":"localhost:1"}):
                self.assertEqual(request(srv,data,url=url,**bad)[0],403)
            self.assertEqual(request(srv,url=url,method="GET")[0],404)
            self.assertEqual(request(srv,data,url=url+"?id=p0001")[0],404)
            for bad in ({"id":"../../secret"},{"id":"thumbs/p0001.webp"},{"id":[]},{"path":"a"},
                        {"part":True},{"part":3},{"part":"2"},{"revision":"stale"},{"ticket":"bad"}):
                self.assertEqual(request(srv,{**data,**bad},url=url)[0],400)
            self.op("list",part=3)
            self.assertEqual(request(srv,data,url=url)[0],400)
            self.assertFalse(self.app.writes)

    def test_archive_change_or_wrong_route_key_fails_closed(self):
        data=dict(part=2,revision=self.rev,**self.receipt())
        self.app.source.status[2]["route_key"]="3"*64
        with self.assertRaises(ValueError): self.app.thumb(data)
        self.app.refresh()
        data.update(self.receipt())
        self.path.write_bytes(self.path.read_bytes()+b"replacement")
        with self.assertRaises(ValueError): self.app.thumb(data)

    def test_static_webp_rejects_bad_size_animation_or_missing_chunk(self):
        with ZipFile(self.path) as z:
            image=z.read("thumbs/p0001.webp")
        self.assertEqual(_static_webp(image),image)
        def chunk(fourcc,data):
            return fourcc+len(data).to_bytes(4,"little")+data+(b"\x00" if len(data)%2 else b"")
        def webp(body):
            return b"RIFF"+(len(body)+4).to_bytes(4,"little")+b"WEBP"+body
        for bad in (image[:-1],image+b"x",webp(chunk(b"ANIM",b"")+image[12:]),
                    webp(chunk(b"VP8L",b"/\x00\x00\x00\x00")),webp(b""),
                    webp(chunk(b"VP8X",b"\x02"+bytes(9))+image[12:])):
            with self.assertRaises(ValueError): _static_webp(bad)

    def test_item_requires_list_id_bool_route_and_not_running(self):
        auth=self.receipt()
        for bad in ({"id":"missing"},{"id":True},{"ticket":""},{"part":3},{"done":0},{"done":False}):
            with self.assertRaises(ValueError): self.op("item",**{**auth,"done":True,**bad})
        self.app.native=MagicMock()
        self.app.native.poll.return_value=None
        with self.assertRaises(ValueError): self.op("item",done=True,**auth)
        with self.assertRaises(ValueError): self.op("prepare")
        self.app.native=None
        self.app.key_override="0"*64
        with self.assertRaises(ValueError): self.op("item",done=True,**auth)
        self.assertFalse(self.app.writes)
        self.app.key_override=None
        auth=self.receipt()
        result=self.op("item",done=True,**auth)
        self.assertEqual(self.app.writes,[("--r5-set-item",2,(1,1))])
        with self.assertRaises(ValueError): self.op("item",done=False,**auth)
        self.op("item",done=False,id=auth["id"],ticket=result["list"]["ticket"])
        self.assertEqual(self.app.writes[-1],("--r5-set-item",2,(1,0)))

    def test_reset_requires_own_single_use_confirmation_and_idle(self):
        self.app.states[2]=[1,2]
        self.app.states[3]=[1,1]
        self.app.refresh()
        self.assertEqual(self.op("prepare-reset")["count"],2)
        with self.assertRaises(ValueError): self.op("mark",confirm=self.op("prepare-reset")["confirm"])
        with self.assertRaises(ValueError): self.op("reset",confirm=self.op("prepare")["confirm"])
        with self.assertRaises(ValueError): self.op("reset",part=3,confirm=self.op("prepare-reset")["confirm"])
        code=self.op("prepare-reset")["confirm"]
        self.app.states[2]=[1,0]
        with self.assertRaises(ValueError): self.op("reset",confirm=code)
        self.assertFalse(self.app.writes)
        code=self.op("prepare-reset")["confirm"]
        self.app.tools=MagicMock()
        self.app.tools.poll.return_value=None
        with self.assertRaises(ValueError): self.op("reset",confirm=code)
        self.app.tools=None
        code=self.op("prepare-reset")["confirm"]
        self.op("reset",confirm=code)
        with self.assertRaises(ValueError): self.op("reset",confirm=code)
        self.assertEqual(self.app.states[2],[0,0])
        self.assertEqual(self.app.states[3],[1,1])
        self.assertEqual(len(self.app.writes),1)

    def test_owned_stop_no_pid_no_forced_kill_waits_for_real_exit(self):
        app=self.app
        signal=MagicMock(token="e"*32)
        with patch.object(app,"make_stop",return_value=signal), \
             patch.object(app,"executable",return_value=Path("trusted.exe")), \
             patch.object(player.subprocess,"Popen") as popen:
            child=popen.return_value
            child.poll.return_value=None
            child.wait.side_effect=subprocess.TimeoutExpired("guide",1.5)
            snap=self.op("start")
            opts=popen.call_args.args[0]
            self.assertEqual(opts[-2:],["--stop-token","e"*32])
            self.assertNotIn("e"*32,json.dumps(snap))
            base=dict(op="stop",revision=self.rev,run_id=snap["run_id"])
            for bad in ({"run_id":"stale"},{"pid":1},{"revision":"wrong"}):
                with self.assertRaises(ValueError): app.action({**base,**bad})
            signal.send.assert_not_called()
            self.assertTrue(app.action(base)["stopping"])
            with self.assertRaises(ValueError): self.op("prepare")
            with self.assertRaises(ValueError): app.action(base)
            signal.send.assert_called_once()
            signal.close.assert_not_called()
            child.kill.assert_not_called()
            child.terminate.assert_not_called()
            child.poll.return_value=child.returncode=0
            self.assertFalse(app.running())
            signal.close.assert_called_once()
            with self.assertRaises(ValueError): app.action(base)

    def test_exclusive_manual_reset_event_retries_collision(self):
        k=MagicMock()
        k.CreateEventW.side_effect=[11,22]
        with patch.object(ctypes,"WinDLL",return_value=k,create=True), \
             patch.object(ctypes,"get_last_error",side_effect=[183,0],create=True), \
             patch.object(ctypes,"set_last_error",create=True):
            s=StopSignal()
        self.assertEqual(k.CreateEventW.call_args.args,(None,True,False,"Local\\TeyvatGuideStop_"+s.token))
        self.assertRegex(s.token,r"^[a-f0-9]{32}$")
        self.assertEqual(k.CloseHandle.call_args.args,(11,))
        s.send()
        k.SetEvent.assert_called_once_with(22)
        s.close()
        s.close()
        self.assertEqual(k.CloseHandle.call_count,2)
        self.assertEqual(k.CloseHandle.call_args.args,(22,))

    def test_scale_and_manual_gate(self):
        doc=read_doc(self.app.source.series)
        for value in (True,None,0,.1249,4.631,"1.43",float("nan")):
            with self.assertRaises(ValueError): validate_manifest({**doc,"default_scale":value})
        for value in (.125,1.43,4.63):
            validate_manifest({**doc,"default_scale":value})
        with self.assertRaises(ValueError): validate_manifest({**doc,"auto_mark_allowed":0})
        snap=self.app.action(dict(op="settings",revision=self.rev,theme="minimal",auto="all",preview=False))
        self.assertEqual((snap["auto"],snap["theme"]),("off","minimal"))


if __name__ == "__main__":
    unittest.main()
