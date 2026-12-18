"""Headless launch, data-boundary and progress tests. No Windows GUI or real media."""
from __future__ import annotations

from dataclasses import replace
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch

from learner import launcher_core as core
from learner.groute_learner.series_catalog import write_doc

BASE=core.ROOT
DEMO=core.demo_series()
ATLAS=DEMO.parent/"series-demo.gmap"


class Backend(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory(prefix="TG R3 & 试用 ")
        self.addCleanup(tmp.cleanup)
        self.tmp=Path(tmp.name).resolve()
        self.exe=self.tmp/"TeyvatGuide.exe"
        self.exe.touch()
        self.media=self.tmp/"视频 (A) & B"
        self.media.mkdir()
        (self.media/"P02.mp4").touch()

    def test_stdlib_only_self_test(self):
        # -S keeps the ordinary site-packages out; an import hook also rejects
        # numerical packages in environments that inject them via PYTHONPATH.
        src="""import sys,runpy
class Guard:
 def find_spec(self,name,*a):
  if name in ('PIL','numpy','yt_dlp'):
   raise ImportError(name)
sys.meta_path.insert(0,Guard())
sys.argv=['launcher.py','--self-test']
runpy.run_path('launcher.py',run_name='__main__')"""
        proc=subprocess.run([sys.executable,"-B","-S","-c",src],capture_output=True,cwd=BASE,
                            encoding="utf-8",timeout=20)
        self.assertEqual(proc.returncode,0,proc.stderr)
        self.assertIn("31P / 23005 s",proc.stdout)

    def test_title_counts(self):
        doc=core.load_catalog()
        self.assertEqual(core.duration(23005),"6:23:25")
        self.assertEqual(core.duration(1194),"19:54")
        self.assertEqual(len(doc["parts"]),31)
        all_parts=core.selected_summary(doc,set(range(1,32)))
        for text in ("宝箱 346","神瞳 140","影生翼滴 58","纽扣 140","蓝图 9","摩拉 1"):
            self.assertIn(text,all_parts)
        self.assertIn("重列宝箱 36",core.title_info(doc["parts"][30]))
        self.assertIn("累计成就 18",core.title_info(doc["parts"][1]))
        self.assertIn("6 级余 15",core.title_info(doc["parts"][29]))
        self.assertIn("启圣之尘 3",core.title_info(doc["parts"][28]))

    def test_demo_and_native_modes(self):
        self.assertEqual(core.native_command(demo=True,base=self.tmp),[str(self.exe),"--demo"])
        for auto in ("off","core","all"):
            argv=core.native_command(DEMO,ATLAS,theme="minimal",auto=auto,calibrate=True,base=self.tmp)
            self.assertEqual(argv,[str(self.exe),"--series",str(DEMO),"--map",str(ATLAS),
                                   "--theme","minimal","--auto-mark-mode",auto,"--calibrate"])
        one=core.native_command(DEMO.parent/"P02.groute",base=self.tmp)
        self.assertEqual(one[1],"--route")
        self.assertEqual(one[4],str(ATLAS))
        with self.assertRaises(ValueError):
            core.native_command(DEMO,ATLAS,auto="enabled; echo X",base=self.tmp)

    def test_reject_stale_map_and_metadata_only_launch(self):
        path=self.tmp/ATLAS.name
        data=ATLAS.read_bytes()
        path.write_bytes(data[:-1]+bytes([data[-1]^1]))
        with self.assertRaisesRegex(ValueError,"摘要"):
            core.native_command(DEMO,path,base=self.tmp)
        doc=self.tmp/"titles.json"
        write_doc(core.load_catalog(),doc)
        with self.assertRaisesRegex(ValueError,"标题目录"):
            core.native_command(doc,path,base=self.tmp)

    def test_builder_and_calibration(self):
        (self.tmp/"gmap_build.exe").touch()
        names=[self.tmp/"地表 & 1.jpg",self.tmp/"图层-B.png"]
        for p in names:
            p.touch()
        dest=self.tmp/"测试路线.gmap"
        command=core.map_command(names,"1.4",dest,self.tmp)
        self.assertEqual(command[1:],["--output",str(dest),"--pixels-per-meter","1.4",*map(str,names)])
        for bad in ("nan","0","inf","--foo",""):
            with self.assertRaises(ValueError):
                core.map_command(names,bad,dest,self.tmp)
        with self.assertRaisesRegex(ValueError,"同一"):
            core.map_command(names*2,"1",dest,self.tmp)
        dest.touch()
        with self.assertRaisesRegex(ValueError,"已存在"):
            core.map_command(names,"1",dest,self.tmp)

    def test_drag_coordinate_scaling_and_validation(self):
        self.assertEqual(core.drag_box((60,50),(10,10),2,(960,540),"minimap"),(40,20,80,80))
        self.assertEqual(core.drag_box((5,1),(740,600),2,(960,540),"prompt"),(10,2,950,538))
        self.assertEqual(core.rect_args({"prompt":"off","loot":"4，5，32，40"}),["--prompt","off","--loot","4,5,32,40"])
        for roi in ("off","0,0,15,15","0,0,50,40","0,0,4","-1,0,60,60"):
            with self.assertRaises(ValueError):
                core.rect_args({"minimap":roi})

    def test_progress_pins_route_and_map(self):
        f=self.tmp/"我的进度.json"
        self.assertEqual(core.progress_command("export",f,DEMO,ATLAS,base=self.tmp),
                         [str(self.exe),"--series",str(DEMO),"--map",str(ATLAS),"--export-progress",str(f)])
        with self.assertRaisesRegex(ValueError,"核实"):
            core.progress_result("export",['{"exported_parts":3}'],f)
        f.write_text("{}",encoding="utf-8")
        self.assertIn("3 个分 P",core.progress_result("export",['{"exported_parts":3}'],f))
        self.assertEqual(core.progress_command("import",f,DEMO,ATLAS,base=self.tmp)[-2:],["--import-progress",str(f)])
        with self.assertRaisesRegex(ValueError,"已存在"):
            core.progress_command("export",f,DEMO,ATLAS,base=self.tmp)
        with self.assertRaisesRegex(ValueError,"独立"):
            core.progress_command("export",self.tmp/"config.json",DEMO,ATLAS,base=self.tmp)
        report=dict(exact=1,sequence=2,nearby=3,applied=6,existing=4,unmatched=1,conflicts=2)
        text=core.progress_result("import",[json.dumps(report)],f)
        self.assertIn("已合并 6",text)
        self.assertIn("冲突保留原状 2",text)
        report["applied"]=8
        with self.assertRaisesRegex(ValueError,"核实"):
            core.progress_result("import",[json.dumps(report)],f)

    def test_config_is_read_only(self):
        f=self.tmp/"config.json"
        raw=json.dumps(dict(format_version=1,theme="minimal",auto_mark_mode="core",route="d/series.json",
                            map="a.gmap",other_field="retained"))
        f.write_text(raw)
        self.assertEqual(core.default_config(self.tmp),dict(theme="minimal",auto_mark_mode="core",
                         route=str(self.tmp/"d"/"series.json"),map=str(self.tmp/"a.gmap")))
        self.assertEqual(f.read_text(),raw)

    def test_no_shell_worker_and_pre_cancel(self):
        payload="a b & x;echo test | abc %HOME% $(echo BAD)"
        lines=[]
        code=core.run_lines([sys.executable,"-c","import sys;print(sys.argv[1]);print('test',file=sys.stderr)",payload],
                            lines.append,base=self.tmp)
        self.assertEqual(code,0)
        self.assertCountEqual(lines,[payload,"test"])
        stop=threading.Event()
        stop.set()
        with patch("subprocess.Popen") as fork:
            self.assertEqual(core.run_lines([sys.executable,"-V"],lines.append,cancelled=stop),130)
            fork.assert_not_called()
        with self.assertRaises(ValueError):
            core.run_lines("cmd /c echo hi",lines.append)
        during=threading.Event()
        code=core.run_lines([sys.executable,"-u","-c","import time;print('ready');time.sleep(4)"],
                            lambda _:during.set(),base=self.tmp,cancelled=during)
        self.assertEqual(code,130)

    def test_local_only_and_demo_rejection(self):
        for bad in ("https://example.invalid/video.mp4","//host/share/file","\\\\host\\share\\file",""):
            with self.assertRaises(ValueError):
                core.local(bad,"本地录像")
        job=core.Study((2,),str(ATLAS),str(self.media),str(self.tmp/"output"),True)
        with self.assertRaisesRegex(ValueError,"演示地图"):
            core.study_command(job,{},self.tmp)
        with self.assertRaisesRegex(ValueError,"先确认"):
            core.study_command(replace(job,registered=False),{},self.tmp)
        with self.assertRaisesRegex(ValueError,"匹配"):
            core.study_command(replace(job,selected=(3,)),{},self.tmp)

    def test_selected_parts_and_explicit_network_permission(self):
        for name in ("gtrack_core.dll","yt-dlp.exe","ffmpeg.exe","ffprobe.exe"):
            (self.tmp/name).touch()
        job=core.Study((2,3),str(ATLAS),str(self.media),str(self.tmp/"output"),True)
        # Command construction only. Never start a process or contact a server.
        with patch.object(core,"sha256",return_value="a"*64), patch.object(core.importlib.util,"find_spec",return_value=object()),patch("subprocess.Popen") as fork:
            args=core.study_command(job,{},self.tmp)
            self.assertNotIn("--allow-public-download",args)
            self.assertEqual(args[args.index("--parts")+1],"2,3")
            self.assertEqual(args[args.index("--videos")+1],str(self.media))
            with self.assertRaisesRegex(ValueError,"重新检查"):
                core.study_command(replace(job,public=True),{},self.tmp)
            cmd=core.study_command(replace(job,public=True,public_parts=(3,)),{},self.tmp)
            self.assertEqual(cmd[-3:],["--allow-public-download","--public-parts","3"])
            fork.assert_not_called()

    def test_missing_dependencies(self):
        with patch.object(core.importlib.util,"find_spec",return_value=None):
            with self.assertRaisesRegex(ValueError,"NumPy、Pillow"):
                core.learner_deps(self.tmp)
        with patch.object(core,"locate",return_value=None):
            for key,word in (("ffprobe","ffprobe"),("ffmpeg","ffmpeg"),("yt-dlp","yt-dlp"),("native","TeyvatGuide.exe")):
                with self.assertRaisesRegex(ValueError,word):
                    core.need(self.tmp,key)

    def test_reconciliation_and_active_embeds(self):
        count,lines=core.result_lines(DEMO,(1,2,3))
        self.assertEqual(count,3)
        self.assertTrue(any("缺号 蓝图 64" in s and "标题外 蓝图 63" in s for s in lines))
        out=self.tmp/"active.html"
        self.assertEqual(core.review_page(DEMO,out),(["P01.groute","P02.groute","P03.groute"],[]))
        self.assertNotIn(str(DEMO.parent),out.read_text(encoding="utf-8"))
        self.assertIn("connect-src 'none'",out.read_text(encoding="utf-8"))
        linked,rest=core.review_page(DEMO,self.tmp/"fallback.html",embed_limit=0)
        self.assertFalse(linked)
        self.assertEqual(len(rest),3)
        with self.assertRaises(FileExistsError):
            core.review_page(DEMO,out)

    def test_unsafe_or_wrong_part_never_embedded(self):
        bad=core.read_doc(DEMO)
        path=self.tmp/"manifest.json"
        bad["parts"][0]["route"]="../P01.groute"
        write_doc(bad,path)
        with self.assertRaises(ValueError):
            core.review_page(path,self.tmp/"bad.html")
        bad["parts"][0]["route"]="P01.groute"
        write_doc(bad,path,True)
        shutil.copy(DEMO.parent/"P02.groute",self.tmp/"P01.groute")
        with self.assertRaisesRegex(ValueError,"编号"):
            core.review_page(path,self.tmp/"bad.html")
        self.assertFalse((self.tmp/"bad.html").exists())

    def test_bat_entrypoints(self):
        for name in ("启动荒泷派宝箱助手.bat","一键体验演示模式.bat"):
            raw=(BASE/name).read_bytes()
            self.assertTrue(raw.isascii())
            self.assertNotIn(b"\n",raw.replace(b"\r\n",b""))
            text=raw.decode()
            self.assertIn('"%~dp0',text)
            if name.startswith("启动"):
                self.assertLess(text.index("runtime-python"),text.index("py.exe -3.11"))
                self.assertIn("pythonw.exe",text)
            else:
                self.assertIn('"TeyvatGuide.exe" --demo'.replace('"Teyvat','"%~dp0Teyvat'),text)
                self.assertNotIn("python",text.lower())

    def test_offline_tcl_controller_when_available(self):
        # A real Tcl interpreter is sufficient to exercise the selection model;
        # this is explicitly not a GUI pixel or Windows integration test.
        import launcher
        if launcher.tk is None:
            self.skipTest("Tk module not installed on this test host")
        root=launcher.tk.Tcl()
        app=launcher.App.__new__(launcher.App)
        app.catalog=core.load_catalog()
        app.selected=set()
        app.summary=launcher.tk.StringVar(root)
        app.title_line=launcher.tk.StringVar(root)
        app.refresh_table=lambda:None
        app.select((2,))
        app.toggle("3")
        self.assertEqual(app.selected,{2,3})
        self.assertIn("已选 2 P",app.summary.get())
        self.assertIn("凝露镇",app.title_line.get())
        app.toggle("2")
        self.assertEqual(app.selected,{3})


if __name__=="__main__":
    unittest.main()
