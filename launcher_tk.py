#!/usr/bin/env python3
"""荒泷派宝箱助手 · TeyvatGuide · 至冬 7.0 · 高级工具. Python 3.11+ / tkinter, no third-party UI dependencies."""
from __future__ import annotations

from datetime import datetime
import importlib.util
import os
from pathlib import Path
import queue
import subprocess
import sys
import tempfile
import threading
import uuid
import webbrowser

ROOT = Path(__file__).resolve().parent
if str(ROOT) not in sys.path:
    sys.path.insert(0,str(ROOT))

from learner import launcher_core as core

try:
    import tkinter as tk
    from tkinter import filedialog as fd, messagebox as mb, ttk
except ImportError:
    tk = None

TITLE = "荒泷派宝箱助手"
PAGES = ("🚀 启动游戏悬浮伴侣", "📺 影月月至冬7.0 分P学习中心", "🗺️ 打开荒泷派路线校对台", "演示模式与进度备份")
ROUTE_FILTER = (("路线或分 P 清单","*.groute *.json"),("路线包","*.groute"),("分 P 清单","*.json"))
CLIP_FILTER = (("本地录像","*.mp4 *.mkv *.mov *.webm *.m4v *.avi *.flv *.ts"),)
MAP_FILTER = (("已编译地图","*.gmap"),)
JSON_FILTER = (("进度备份","*.json"),)
BG, BOX, INSET = "#18161a", "#262329", "#1d1c22"
INK, DIM, LINE = "#fff3df", "#c3b8b9", "#504449"
GOLD, RUST, MINT = "#ffd182", "#9e3837", "#8ae0bd"
FONT = "Microsoft YaHei UI" if os.name=="nt" else "Noto Sans CJK SC"


def open_local(path):
    """Only locally generated HTML or guide files reach the default application."""
    p=core.local(path, "本地文件", (".html",".png",".md"))
    if os.name=="nt":
        os.startfile(str(p))
    elif not webbrowser.open(p.as_uri(),new=2):
        raise ValueError(f"未找到默认浏览器。请手动打开 {p}")


def style(root):
    root.title(TITLE+"  ·  TeyvatGuide · 至冬 7.0 · 高级工具")
    root.configure(bg=BG)
    root.option_add("*Font",(FONT,10))
    root.option_add("*TCombobox*Listbox.background",BOX)
    root.option_add("*TCombobox*Listbox.foreground",INK)
    root.option_add("*TCombobox*Listbox.selectBackground",RUST)
    root.option_add("*TCombobox*Listbox.selectForeground",INK)
    s=ttk.Style(root)
    if "clam" in s.theme_names():
        s.theme_use("clam")
    s.configure(".",background=BOX,foreground=INK,font=(FONT,10),bordercolor=LINE,
                darkcolor=LINE,lightcolor=LINE,focuscolor=GOLD)
    s.configure("TButton",padding=(12,7),background="#433238",foreground=INK,relief="flat")
    s.map("TButton",background=[("active","#614549"),("pressed",RUST)],foreground=[("disabled",DIM)])
    s.configure("Go.TButton",background=GOLD,foreground="#34221a",font=(FONT,10,"bold"))
    s.map("Go.TButton",background=[("active","#ffe1a7"),("pressed","#efb35e")],
          foreground=[("active","#34221a"),("pressed","#34221a")])
    for widget in ("TCheckbutton","TRadiobutton"):
        s.configure(widget,background=BOX,foreground=INK,indicatorbackground=INSET,indicatorforeground=GOLD)
        s.map(widget,background=[("active",BOX)],foreground=[("active",GOLD)],indicatorbackground=[("selected",GOLD)])
    for widget in ("TEntry","TCombobox"):
        s.configure(widget,fieldbackground=INSET,foreground=INK,insertcolor=INK,padding=5,arrowcolor=GOLD)
        s.map(widget,fieldbackground=[("readonly",INSET)],foreground=[("readonly",INK)])
    s.configure("Treeview",background=INSET,fieldbackground=INSET,foreground=INK,
                rowheight=max(28,round(root.winfo_fpixels("1i")*.29)),font=(FONT,9))
    s.configure("Treeview.Heading",background="#41343b",foreground=GOLD,font=(FONT,9,"bold"),padding=4)
    s.map("Treeview",background=[("selected","#61343c")],foreground=[("selected",INK)])
    s.configure("Vertical.TScrollbar",background=LINE,troughcolor=INSET,arrowcolor=GOLD)
    s.configure("Horizontal.TScrollbar",background=LINE,troughcolor=INSET,arrowcolor=GOLD)
    s.configure("Horizontal.TProgressbar",background=GOLD,troughcolor=INSET,borderwidth=0)


def frame(parent, *, bg=BOX, **pack):
    f=tk.Frame(parent,bg=bg)
    f.pack(fill="x",**pack)
    return f


def note(parent,text="",*,fg=DIM,size=10,bold=False,variable=None,pad=3):
    label=tk.Label(parent,bg=parent.cget("background"),fg=fg,font=(FONT,size,"bold" if bold else "normal"),
                   text=text,anchor="w",justify="left",wraplength=750)
    if variable is not None:
        label.configure(textvariable=variable)
    label.pack(fill="x",pady=pad)
    label.bind("<Configure>",lambda ev: label.configure(wraplength=max(150,ev.width-2)))
    return label


def button(parent,title,action,primary=False,side="left"):
    b=ttk.Button(parent,text=title,command=action,style="Go.TButton" if primary else "TButton")
    b.pack(side=side,padx=(0,8),pady=3)
    return b


def field(parent,caption,variable,cmd=None,action="选择…",width=12):
    f=frame(parent,pady=2)
    tk.Label(f,text=caption,bg=BOX,fg=INK,width=width,anchor="w").pack(side="left")
    if cmd:
        button(f,action,cmd,side="right")
    e=ttk.Entry(f,textvariable=variable,width=15)
    e.pack(side="left",fill="x",expand=True,padx=(0,8))
    return e


class App:
    def __init__(self,root):
        self.root=root
        style(root)
        self.tmp=tempfile.TemporaryDirectory(prefix="TeyvatGuide-review-",ignore_cleanup_errors=True)
        self.events=queue.Queue()
        self.busy=False
        self.native=None
        self.cancel_event=None
        self.cfg=core.default_config()
        self.catalog=core.load_catalog()
        self.selected={2}
        self.media={}
        self.inputs={}
        self.roi={name:tk.StringVar(root) for name in core.RECT_NAMES}
        self.route=tk.StringVar(root,value=self.cfg.get("route",""))
        self.atlas=tk.StringVar(root,value=self.cfg.get("map",""))
        self.clips=tk.StringVar(root)
        self.study_map=tk.StringVar(root)
        self.pins=tk.StringVar(root)
        self.title_line=tk.StringVar(root)
        self.media_line=tk.StringVar(root)
        self.summary=tk.StringVar(root)
        self.status=tk.StringVar(root,value="就绪 · 默认离线")
        self.theme=tk.StringVar(root,value=core.THEMES[self.cfg.get("theme","itto")])
        self.same_set = "沿用本路线已保存档位（首次关闭）"
        self.auto=tk.StringVar(root,value=self.same_set)
        for var in (self.route, self.atlas):
            var.trace_add("write", lambda *_: self.auto.set(self.same_set))
        self.calibrate=tk.BooleanVar(root,value=True)
        self.public=tk.BooleanVar(root)
        self.registered=tk.BooleanVar(root)
        self.scale=tk.StringVar(root,value="1")
        self.rotation=tk.StringVar(root,value="0")
        self.layer=tk.StringVar(root,value="-1")
        self.fps=tk.StringVar(root,value="4")
        self.at=tk.StringVar(root,value="0")
        self.clips.trace_add("write",self.invalidate_media)
        self.study_map.trace_add("write",lambda *_: self.registered.set(False))
        self.build_shell()
        self.show(0)
        root.protocol("WM_DELETE_WINDOW",self.close)
        root.report_callback_exception=self.callback_error
        root.after(80,self.pump)
        self.record("「体验演示」使用独立的三 P 合成示例，不影响正式路线进度。")
        if not core.locate(ROOT,"native"):
            self.record("未找到 TeyvatGuide.exe。当前仍可浏览目录、打开校对台。需要原生伴侣请完整解压 Win64 包。")

    def build_shell(self):
        root=self.root
        w,h=root.winfo_screenwidth(),root.winfo_screenheight()
        root.geometry(f"{min(1110,w-40)}x{min(870,h-80)}")
        root.minsize(min(w-40,770),min(h-80,570))
        top=frame(root,bg=BG,padx=20,pady=(13,6))
        brand=tk.Canvas(top,width=48,height=48,bg=BG,highlightthickness=0)
        brand.pack(side="left",padx=(0,12))
        brand.create_polygon(24,1,47,24,24,47,1,24,fill=RUST,outline=GOLD,width=2)
        brand.create_line(13,24,24,13,35,24,24,35,13,24,fill=GOLD,width=2)
        brand.create_oval(20,20,28,28,fill=GOLD,outline="")
        tk.Label(top,text=TITLE,bg=BG,fg=INK,font=(FONT,18,"bold")).pack(side="left")
        tk.Label(top,text="  至冬 7.0",bg=BG,fg=GOLD,font=(FONT,11,"bold")).pack(side="left")
        button(top,"体验演示",lambda:self.start_native(True),True,side="right")
        button(top,"快速上手",self.guide,side="right")
        nav=frame(root,bg=BG,padx=20,pady=5)
        self.tabs=[]
        for i,title in enumerate(("启动伴侣","分 P 学习中心","路线校对台","演示与备份")):
            b=tk.Button(nav,text=f"0{i+1}    {title}",font=(FONT,10,"bold"),relief="flat",bd=0,pady=9,
                        activebackground=RUST,activeforeground=INK,highlightthickness=1,
                        highlightbackground=LINE,highlightcolor=GOLD,command=lambda n=i:self.show(n))
            b.pack(side="left",fill="x",expand=True,padx=(0,3))
            self.tabs.append(b)
        bottom=frame(root,bg=BG,side="bottom",padx=20,pady=(2,15))
        status=frame(bottom,bg=BG)
        self.stop_button=button(status,"停止学习",self.cancel,side="right")
        self.stop_button.state(["disabled"])
        button(status,"完整日志",self.full_log,side="right")
        self.bar=ttk.Progressbar(status,mode="indeterminate",length=95)
        self.bar.pack(side="right",padx=9)
        tk.Label(status,textvariable=self.status,bg=BG,fg=MINT,anchor="w",width=25).pack(side="left",fill="x",expand=True)
        self.log=tk.Text(bottom,height=4,bg="#100f12",fg=INK,bd=0,padx=10,pady=7,wrap="word",
                         state="disabled",selectbackground="#7e3943",font=(FONT,9))
        self.log.pack(fill="x")
        self.history=[]
        body=tk.Frame(root,bg=BG)
        body.pack(fill="both",expand=True,padx=20,pady=(6,2))
        canvas=self.canvas=tk.Canvas(body,bg=BOX,bd=0,highlightthickness=0)
        scrollbar=ttk.Scrollbar(body,orient="vertical",command=canvas.yview)
        scrollbar.pack(side="right",fill="y")
        canvas.pack(side="left",fill="both",expand=True)
        canvas.configure(yscrollcommand=scrollbar.set)
        self.content=tk.Frame(canvas,bg=BOX,padx=18,pady=12)
        win=canvas.create_window(0,0,anchor="nw",window=self.content)
        canvas.bind("<Configure>",lambda e:canvas.itemconfigure(win,width=e.width))
        self.content.bind("<Configure>",lambda _:canvas.configure(scrollregion=canvas.bbox("all")))
        for seq in ("<MouseWheel>","<Button-4>","<Button-5>"):
            root.bind_all(seq,self.wheel)
        self.pages=[]
        for n,build in enumerate((self.companion_page,self.study_page,self.review_page,self.safe_page)):
            page=tk.Frame(self.content,bg=BOX)
            self.pages.append(page)
            note(page,PAGES[n],fg=GOLD,size=14,bold=True,pad=(0,6))
            build(page)

    def wheel(self,e):
        if e.widget.winfo_toplevel()!=self.root or isinstance(e.widget,(ttk.Treeview,tk.Text,ttk.Combobox)):
            return
        if self.content.winfo_height()>self.canvas.winfo_height():
            self.canvas.yview_scroll(-2 if e.num==4 or e.delta>0 else 2,"units")

    def show(self,n):
        for i,p in enumerate(self.pages):
            self.tabs[i].configure(bg=RUST if i==n else BOX,fg=INK if i==n else DIM)
            p.pack_forget()
        self.pages[n].pack(fill="x")
        self.canvas.yview_moveto(0)

    def file_row(self,p,review=False):
        field(p,"系列 / 路线",self.route,self.choose_route)
        if not review:
            field(p,"配套地图",self.atlas,lambda:self.choose_map(self.atlas))

    def companion_page(self,p):
        note(p,"选择学好的 series.json 或单条 .groute，再选同版本 .gmap。没有真实地图？先试演示，不需要打开游戏。")
        self.file_row(p)
        options=frame(p,pady=(9,2))
        for title,values,var in (("外观",core.THEMES,self.theme),("自动标记",{None:self.same_set, **core.AUTO},self.auto)):
            tk.Label(options,text=title,bg=BOX,fg=INK).pack(side="left",padx=(0,9))
            ttk.Combobox(options,textvariable=var,values=tuple(values.values()),state="readonly",
                         width=13 if var==self.theme else 31).pack(side="left",padx=(0,18))
        ttk.Checkbutton(p,text="启动后显示 5 秒采集框，检查小地图、交互提示和奖励列表",variable=self.calibrate).pack(anchor="w",pady=7)
        note(p,"建议先手动 F9。自动标记只在本机写进度，识别仅经合成数据验证，不会操作游戏。",fg=GOLD)
        actions=frame(p,pady=6)
        button(actions,"启动游戏悬浮伴侣",self.start_native,True)
        button(actions,"用原生选择器打开…",lambda:self.start_native(picker=True))
        button(actions,"去学习路线",lambda:self.show(1))
        note(p,"切回前台的「原神」或 Genshin Impact 窗口。没有正确的采集框时，请先从托盘校准，不要启用自动标记。")
        note(p,"F7 切换分 P    ·    F8 总览    ·    F9 标记    ·    F10 跳过    ·    F11 隐藏 / 恢复    ·    Alt+Z 撤销",fg=INK,bold=True)
        note(p,"本工具非官方。若捕获被拒绝，请停止使用；不要绕开系统或游戏限制。",size=9)

    def study_page(self,p):
        note(p,"你的影月月   ·   BV1BMgj6MEz4   ·   31 P / 6:23:25   ·   仅附标题，未附实录或真实路线。点击行或按空格勾选。",fg=INK)
        actions=frame(p)
        for title,values in (("全选",range(1,32)),("仅主线 P2–29",range(2,30)),("仅 P2",(2,)),("清空",())):
            button(actions,title,lambda seq=values:self.select(seq))
        button(actions,"查看标题目录",self.review_catalog,side="right")
        wrap=frame(p,pady=3)
        cols=("use","part","type","label","duration","details","files")
        self.table=ttk.Treeview(wrap,columns=cols,show="headings",height=6,selectmode="browse")
        bar=ttk.Scrollbar(wrap,command=self.table.yview)
        hb=ttk.Scrollbar(wrap,orient="horizontal",command=self.table.xview)
        self.table.configure(yscrollcommand=bar.set,xscrollcommand=hb.set)
        hb.pack(side="bottom",fill="x")
        bar.pack(side="right",fill="y")
        self.table.pack(side="left",fill="x",expand=True)
        for col,heading,width in zip(cols,("选","分 P","类型","地区 / 摘要","时长","标题明示数量（非实测）","本地录像"),(39,45,53,147,64,385,80)):
            self.table.heading(col,text=heading)
            self.table.column(col,width=width,minwidth=width,anchor="w" if col in ("label","details") else "center",
                              stretch=col in ("label","details"))
        self.table.tag_configure("picked",foreground=GOLD)
        for r in self.catalog["parts"]:
            self.table.insert("","end",iid=str(r["part"]))
        self.table.bind("<ButtonRelease-1>",lambda e:self.toggle(self.table.identify_row(e.y)))
        self.table.bind("<space>",lambda _:self.toggle(self.table.focus()))
        self.table.bind("<<TreeviewSelect>>",lambda _:self.describe(self.table.focus()))
        self.select(self.selected)
        self.table.focus("2")
        self.table.selection_set("2")
        self.describe("2")
        note(p,variable=self.title_line,size=9)
        note(p,variable=self.summary,fg=GOLD,bold=True,size=9)
        note(p,"宝箱编号 346 ≠ 累计成就 345。摩拉总标题 120，仅 #1 明确到 P。P31 的 36 个是重复查漏，不加总。",size=9)
        field(p,"分 P 录像夹",self.clips,self.choose_clips)
        row=frame(p)
        button(row,"检查本地文件",self.scan)
        ttk.Checkbutton(row,text="本次允许 yt-dlp 下载所选 P 中缺失的公开录像（需有权使用）",
                        variable=self.public).pack(side="left",padx=5)
        note(p,variable=self.media_line,size=9)
        field(p,"学习地图",self.study_map,lambda:self.choose_map(self.study_map))
        field(p,"点位表（可选）",self.pins,self.choose_pins)
        note(p,"仅支持与该地图配准的本地 JSON v1。没有可用点位表请留空。吸附不会补造漏掉的事件。",size=9)
        row=frame(p)
        button(row,"PNG / JPG 编译地图…",self.build_map)
        button(row,"画面与定位校准…",self.calibration)
        button(row,"检查学习环境",self.diagnostics)
        ttk.Checkbutton(p,text="已确认这是对应区域的配准地图，图层、比例和小地图框已核对。",
                        variable=self.registered).pack(anchor="w",pady=4)
        row=frame(p)
        button(row,"选择保存位置并学习",self.learn,True)
        button(row,"打开当前校对台",lambda:self.review(self.route.get()))
        note(p,"本地录像请按 P02.mp4、P03.mkv 命名，可放同名字幕。需要 NumPy、Pillow 和 FFmpeg / FFprobe。",size=9)

    def review_page(self,p):
        note(p,"在默认浏览器打开单文件离线工作台。当前路线和系列清单会作为数据内嵌，不会上传或启动服务器。")
        self.file_row(p,review=True)
        row=frame(p,pady=8)
        button(row,"打开荒泷派路线校对台",lambda:self.review(self.route.get()),True)
        button(row,"合成三 P 示例",lambda:self.review(core.demo_series()))
        button(row,"影月月 31 P 标题",self.review_catalog)
        button(row,"空白工作台",lambda:self.review(""))
        note(p,"怎么校对？",fg=GOLD,bold=True,size=12,pad=(15,4))
        note(p,"1   检查每个 P 的缺号、标题外编号和重复号。相同类型的 OCR 数字只是候选，不能直接当作已收集。")
        note(p,"2   点选或拖动点位，核对位置、类别与收集编号。大文件请用「关联路线」手选原名 .groute。")
        note(p,"3   先导出本 P，再导出系列清单。把新文件按原名放进新文件夹，和未改动的分 P 路线放在一起。")
        note(p,"浏览器不会覆盖原始文件。校对记录与本机游玩进度分开保存。关闭助手前请先保存浏览器里的修改。",fg=MINT)

    def safe_page(self,p):
        note(p,"没打开游戏也能体验。演示使用自制三 P 示例，进度单独保存，不与正式进度互通。")
        row=frame(p,pady=5)
        button(row,"一键体验演示模式",lambda:self.start_native(True),True)
        button(row,"打开演示校对台",lambda:self.review(core.demo_series()))
        note(p,"迁移正式进度",fg=GOLD,size=12,bold=True,pad=(14,4))
        note(p,"先从托盘退出正在运行的伴侣，再选要备份或恢复到的路线和配套地图。建议导入前另存一份当前备份。")
        self.file_row(p)
        row=frame(p,pady=6)
        button(row,"导出进度备份…",lambda:self.progress("export"),True)
        button(row,"导入并合并备份…",lambda:self.progress("import"))
        note(p,"只处理当前有效的路线或系列。冲突会保留原状；跳过不算已收集。进度文件包含坐标和编号，请妥善保管。")
        note(p,"备份不是地图或路线的副本。换电脑时还需要原 .gmap、series.json 和各分 P 路线。",fg=MINT)

    def record(self,text):
        entry=f"{datetime.now():%H:%M:%S}  {text}"
        self.history.append(entry)
        if len(self.history)>4000:
            self.history=self.history[-3600:]
        self.log.configure(state="normal")
        self.log.insert("end",entry+"\n")
        if int(self.log.index("end").split(".")[0])>500:
            self.log.delete("1.0","50.0")
        self.log.see("end")
        self.log.configure(state="disabled")

    def full_log(self):
        win=tk.Toplevel(self.root)
        win.title("本次运行日志 · 仅保存在当前窗口")
        log=tk.Text(win,bg=INSET,fg=INK,wrap="word",padx=12,pady=12,width=95,height=25)
        scroll=ttk.Scrollbar(win,command=log.yview)
        scroll.pack(side="right",fill="y")
        log.configure(yscrollcommand=scroll.set)
        log.pack(fill="both",expand=True)
        log.insert("end","\n".join(self.history))
        log.configure(state="disabled")
        log.see("end")

    def problem(self,msg):
        self.status.set("需要检查 · 详情见下方日志")
        self.record(msg)
        mb.showwarning(TITLE,msg,parent=self.root)

    def callback_error(self,kind,value,tb):
        self.problem(str(value) or str(kind.__name__))

    def close(self):
        if self.busy:
            mb.showinfo(TITLE,"当前任务尚未完成。请先停止学习或等待本次操作完成。",parent=self.root)
            return
        self.tmp.cleanup()
        self.root.destroy()

    def new_temp(self,ext):
        return Path(self.tmp.name)/(uuid.uuid4().hex+ext)

    def submit(self,label,work,finish,*,cancellable=False):
        if self.busy:
            raise ValueError("已有任务正在运行。请先等待当前任务完成。")
        self.busy=True
        self.status.set(label+"…")
        self.record(label)
        self.bar.start(12)
        self.cancel_event=threading.Event() if cancellable else None
        cancel=self.cancel_event
        if cancellable:
            self.stop_button.state(["!disabled"])
        def worker():
            try:
                result=work(lambda text:self.events.put(("log",text)),cancel)
                self.events.put(("done",(finish,result)))
            except Exception as ex:
                self.events.put(("error",str(ex) or type(ex).__name__))
        threading.Thread(target=worker,daemon=True).start()

    def cancel(self):
        if self.cancel_event and mb.askyesno(TITLE,"停止学习？已写出的独立文件会保留，但本批清单可能尚未生成。",parent=self.root):
            self.cancel_event.set()
            self.stop_button.state(["disabled"])
            self.status.set("正在停止…")

    def pump(self):
        try:
            for _ in range(100):
                try:
                    event,data=self.events.get_nowait()
                except queue.Empty:
                    break
                if event=="log":
                    self.record(data)
                    continue
                self.busy=False
                self.cancel_event=None
                self.bar.stop()
                self.stop_button.state(["disabled"])
                if event=="error":
                    self.problem(data)
                else:
                    self.status.set("就绪 · 详情见日志")
                    callback,result=data
                    callback(result)
            if self.native and self.native.poll() is not None:
                code=self.native.returncode
                self.native=None
                if code:
                    self.record(f"伴侣已退出（代码 {code}）。请检查路线、地图与系统提示。")
                else:
                    self.record("伴侣已退出。")
        finally:
            self.root.after(80,self.pump)

    def choose_route(self):
        path=fd.askopenfilename(title="选择路线包或系列清单",filetypes=ROUTE_FILTER)
        if not path:
            return
        self.route.set(path)
        self.atlas.set("")
        p=Path(path)
        try:
            d=core.validate_manifest(core.read_doc(p)) if p.suffix.lower()==".json" else core.read_archive(p,decode_images=False)[0]
            if d.get("map") and (p.parent/d["map"]).is_file():
                self.atlas.set(str(p.parent/d["map"]))
            elif not d.get("map"):
                self.record("这是标题目录或不带地图的清单。可在校对台浏览；没有路线时不能启动定位。")
        except (ValueError,OSError,TypeError) as e:
            self.record("读取失败："+str(e))

    def choose_map(self,var):
        path=fd.askopenfilename(title="选择同版本 .gmap",filetypes=MAP_FILTER)
        if path:
            w,h,z,ppm=core.map_info(Path(path))
            var.set(path)
            self.record(f"地图 {w} × {h}，{z} 层，每米 {ppm:g} 像素。请确认与实际区域配准。")

    def start_native(self,demo=False,picker=False):
        if self.native and self.native.poll() is None:
            raise ValueError("伴侣仍在运行。请先从系统托盘退出，再切换路线或演示。")
        route,atlas=self.route.get(),self.atlas.get()
        theme=next(k for k,v in core.THEMES.items() if v==self.theme.get())
        auto=None if picker else next((k for k,v in core.AUTO.items() if v==self.auto.get()),None)
        calibrate=self.calibrate.get()
        def work(log,_):
            return core.native_command(route,atlas,theme=theme,auto=auto,calibrate=calibrate,demo=demo,picker=picker)
        def launch(argv):
            self.native=subprocess.Popen(argv,cwd=ROOT,shell=False,stdin=subprocess.DEVNULL,
                                         stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            self.record("已发出演示启动请求，演示进度与正式进度隔离。" if demo else
                        "已发出启动请求。请将游戏切到前台；托盘右键可校准或退出。")
        self.submit("准备合成演示" if demo else "检查路线和配套地图",work,launch)

    def progress(self,mode):
        if self.native and self.native.poll() is None:
            raise ValueError("请先从托盘退出伴侣，再备份或合并进度。")
        route,atlas=self.route.get(),self.atlas.get()
        if not route:
            raise ValueError("请先选择正式路线或系列清单。")
        if mode=="export":
            path=fd.asksaveasfilename(title="备份本系列进度",filetypes=JSON_FILTER,
                  initialfile=f"TeyvatGuide-进度-{datetime.now():%Y%m%d-%H%M%S}.json",defaultextension=".json")
        else:
            path=fd.askopenfilename(title="合并到当前路线",filetypes=JSON_FILTER)
            if path and not mb.askyesno("确认合并进度",f"从：{path}\n合并到：{route}\n\n请先备份当前进度。冲突会保留原状，不能用 Alt+Z 撤销本次导入。继续？",
                                        default="no",parent=self.root):
                return
        if not path:
            return
        def work(log,_):
            cmd=core.progress_command(mode,path,route,atlas)
            lines=[]
            code=core.run_lines(cmd,lines.append)
            if code:
                raise ValueError("原生进度校验未通过。请核对系列、地图和备份原件。\n"+"\n".join(lines[-3:]))
            return core.progress_result(mode,lines,path)
        def done(text):
            self.record(text)
            mb.showinfo("进度操作结果",text,parent=self.root)
        self.submit("备份进度" if mode=="export" else "校验并合并进度",work,done)

    def review(self,active):
        dest=self.new_temp(".html")
        def work(log,_):
            return core.review_page(active,dest)
        def done(result):
            linked,rest=result
            open_local(dest)
            self.record("已请求浏览器打开离线校对台。"+(f"已内嵌 {len(linked)} 份对应路线。" if linked else ""))
            if rest:
                self.record("部分路线过大或不在同一文件夹，请在校对台手动关联："+"、".join(rest))
        self.submit("打包离线校对页",work,done)

    def review_catalog(self):
        path=self.new_temp(".json")
        from learner.groute_learner.series_catalog import write_doc
        write_doc(self.catalog,path)
        self.review(path)

    def guide(self):
        raw=(ROOT/"快速上手指南.md").read_text(encoding="utf-8-sig")
        win=tk.Toplevel(self.root)
        win.title("快速上手指南")
        t=tk.Text(win,width=76,height=27,padx=18,pady=16,bg=BOX,fg=INK,wrap="char",spacing3=5,font=(FONT,10))
        sb=ttk.Scrollbar(win,command=t.yview)
        sb.pack(side="right",fill="y")
        t.configure(yscrollcommand=sb.set)
        t.pack(fill="both",expand=True)
        t.tag_configure("title",foreground=GOLD,font=(FONT,12,"bold"))
        for s in raw.splitlines():
            t.insert("end",s.lstrip("# " if s.startswith("#") else " " ).replace("**","").replace(chr(96),"")+"\n",
                     "title" if s.startswith("#") else "normal")
        t.configure(state="disabled")

    def describe(self,iid):
        if iid:
            p=self.catalog["parts"][int(iid)-1]
            self.title_line.set(f"P{int(iid):02d}  ·  {p['title']}  ·  CID {p['cid']}")

    def toggle(self,iid):
        if iid:
            self.select(self.selected.symmetric_difference({int(iid)}))
            self.describe(iid)
        return "break"

    def select(self,seq):
        self.selected=set(seq)
        self.summary.set(core.selected_summary(self.catalog,self.selected))
        self.refresh_table()

    def refresh_table(self):
        for row in self.catalog["parts"]:
            n=row["part"]
            expected=row["expected"]
            num=len(self.media.get(n,()))
            status=("未匹配" if self.clips.get() else "未选择") if not num else ("已找到" if num==1 else "重名")
            values=("☑" if n in self.selected else "☐",f"P{n:02d}",core.ROLES[row["role"]],
                    expected.get("label") or row["title"].split(" ")[0],core.duration(row["duration"]),core.title_info(row),status)
            self.table.item(str(n),values=values,tags=("picked",) if n in self.selected else ())
        self.media_line.set("已勾选中，本地唯一匹配 "+str(sum(len(self.media.get(n,()))==1 for n in self.selected))
                            +" P。未匹配的文件不会按文件名排序猜测。" if self.clips.get()
                            else "还未选择录像夹。默认仅学习本地视频，不会主动联网。")

    def invalidate_media(self,*_):
        self.media={}
        self.registered.set(False)
        if hasattr(self,"table"):
            self.refresh_table()

    def choose_pins(self):
        chosen=fd.askopenfilename(title="选择已配准的本地点位表",filetypes=(("点位表","*.json"),))
        if chosen:
            self.pins.set(chosen)

    def choose_clips(self):
        path=fd.askdirectory(title="选择分 P 录像所在文件夹",mustexist=True)
        if path:
            self.clips.set(path)
            self.scan()

    def scan(self):
        if not self.clips.get():
            raise ValueError("请选择一个本地录像文件夹。")
        self.media=core.match_videos(core.local(self.clips.get(),"录像文件夹",folder=True),self.catalog)
        self.refresh_table()

    def diagnostics(self):
        lines=["启动器使用 Python 标准库和 tkinter，无需安装其他包。",""]
        for key,label in (("native","悬浮伴侣"),("builder","地图编译器"),("core","定位库"),
                          ("ffmpeg","FFmpeg"),("ffprobe","FFprobe"),("yt-dlp","yt-dlp（仅公开下载）")):
            path=core.locate(ROOT,key)
            found=bool(path) or (key=="yt-dlp" and importlib.util.find_spec("yt_dlp"))
            lines.append(f"{label}：{'已找到' if found else '未找到'}")
        for name in ("numpy","PIL"):
            lines.append(f"{'Pillow' if name=='PIL' else 'NumPy'}：{'已找到' if importlib.util.find_spec(name) else '未找到'}")
        lines+=["","这是文件检测，不等于已通过运行验证。","可将 FFmpeg、FFprobe 和可选的 yt-dlp.exe 放入 tools 文件夹。"]
        mb.showinfo("本地学习环境","\n".join(lines),parent=self.root)

    def learn(self):
        selected=tuple(sorted(self.selected))
        paths=self.clips.get()
        matches,missing,ambiguous=core.match_parts(self.catalog,paths,selected)
        self.media=matches
        self.refresh_table()
        public=self.public.get()
        self.public.set(False)  # authorization applies to one action only, never to the next run
        if ambiguous:
            self.record("多个视频同属一个 P，已排除："+"、".join(f"P{i}" for i in ambiguous))
        if missing:
            hint="、".join(f"P{i}" for i in missing)
            if public:
                if not mb.askyesno("仅本次公开下载",
                         f"本地缺少：{hint}。\n允许 yt-dlp 仅尝试这 {len(missing)} 个公开分 P？请确认有权获取和处理。"
                         "\n可能耗费大量流量与磁盘。不会登录或读取浏览器 Cookie，遇到访问限制即停止公开批次。",
                         default="no",parent=self.root):
                    return
            else:
                if len(missing)+len(ambiguous)==len(selected):
                    raise ValueError("没有唯一匹配的本地视频。可选择 P02.mp4 等的上级文件夹；若有权获取公开分 P，需单独勾选联网。")
                self.record("缺少本地录像，仅记录缺失状态："+hint)
        output=fd.askdirectory(title="选择保存位置（自动新建本次子目录）",mustexist=True)
        if not output:
            return
        folder=Path(output)/f"至冬-{datetime.now():%Y%m%d-%H%M%S}-{uuid.uuid4().hex[:5]}"
        job=core.Study(selected,self.study_map.get(),paths,str(folder),self.registered.get(),public,
                       self.scale.get(),self.rotation.get(),self.layer.get(),self.fps.get(),tuple(missing) if public else (), self.pins.get())
        roi={k:v.get() for k,v in self.roi.items()}
        def work(log,cancel):
            cmd=core.study_command(job,roi)
            log(f"保存至 {folder}")
            result=core.run_lines(cmd,log,cancelled=cancel)
            if result==130:
                return None
            if result not in (0,3):
                raise ValueError(f"学习未完成（代码 {result}）。请查看日志，检查视频、配准地图和依赖项。")
            return core.result_lines(folder/"series.json",selected)
        def done(result):
            if result is None:
                self.record("已停止。本次目录中的文件可能不完整，未自动切换现有路线。")
                return
            count,lines=result
            for s in lines:
                self.record(s)
            self.status.set(lines[-1])
            if count:
                self.route.set(str(folder/"series.json"))
                self.atlas.set(job.atlas)
                if mb.askyesno("学习完成",lines[-1]+"\n已选中本次清单。现在打开校对台？",parent=self.root):
                    self.review(self.route.get())
            else:
                mb.showwarning("没有生成路线",lines[-1]+"\n请查看「完整日志」逐 P 检查。",parent=self.root)
        self.submit("学习已选分 P",work,done,cancellable=True)

    def popup(self,title,width):
        window=tk.Toplevel(self.root)
        window.title(title)
        window.configure(bg=BOX)
        window.transient(self.root)
        container=tk.Frame(window,bg=BOX,padx=18,pady=14)
        container.pack(fill="both",expand=True)
        window.minsize(min(self.root.winfo_screenwidth()-40,width),1)
        return window,container

    def build_map(self):
        core.need(ROOT,"builder")
        win,p=self.popup("编译配准地图",640)
        note(p,"地图图层 · 第一张是地表（0 层）",fg=GOLD,size=12,bold=True)
        note(p,"请选择自己有权使用、同尺寸、同原点的 PNG / JPG 图。编译只建立定位索引，不能自动识别比例或地区。")
        files=[]
        listing=tk.Listbox(p,bg=INSET,fg=INK,selectbackground=RUST,selectforeground=INK,
                           activestyle="none",height=5,width=52,exportselection=False)
        listing.pack(fill="x",pady=5)
        def redraw(at=0):
            listing.delete(0,"end")
            for i,path in enumerate(files):
                listing.insert("end",f"   {i}   ·   {Path(path).name}")
            if files:
                listing.selection_set(at)
                listing.see(at)
        def add():
            picked=fd.askopenfilenames(parent=win,title="添加地图图层（确认排列顺序）",
                                        filetypes=(("地图图片","*.png *.jpg *.jpeg"),))
            if picked:
                files.extend(picked)
                redraw(len(files)-1)
        def change(delta):
            chosen=listing.curselection()
            if not chosen:
                return
            i=chosen[0]
            if not delta:
                files.pop(i)
                redraw(max(0,i-1))
            elif 0<=i+delta<len(files):
                files[i],files[i+delta]=files[i+delta],files[i]
                redraw(i+delta)
        r=frame(p)
        button(r,"添加图层…",add)
        button(r,"上移",lambda:change(-1))
        button(r,"下移",lambda:change(1))
        button(r,"移除",lambda:change(0))
        ppm=tk.StringVar(win)
        field(p,"每米像素数",ppm)
        note(p,"用地图中两点的像素距离 ÷ 真实距离（米）。没有可靠比例时请先标定，不要填猜测值。")
        def build():
            if not files:
                raise ValueError("请先添加校准好的图层图片。")
            core.number(ppm.get(),"每米像素数",.001,100000)
            output=fd.asksaveasfilename(parent=win,title="保存全新地图（不覆盖旧文件）",filetypes=MAP_FILTER,
                                        defaultextension=".gmap",initialfile="atlas.gmap")
            if not output:
                return
            cmd=core.map_command(files,ppm.get(),output)
            def work(log,_):
                if core.run_lines(cmd,log)!=0:
                    raise ValueError("地图编译失败。请确认图片格式、各层尺寸、校准比例和保存位置。")
                return core.map_info(Path(output))
            def done(info):
                self.study_map.set(output)
                self.record(f"已选择新地图：{output}。{info[0]} × {info[1]}，{info[2]} 层；请再确认与录像配准。")
            self.submit("编译地图",work,done)
            win.destroy()
        row=frame(p,pady=5)
        button(row,"保存并编译",build,True)
        button(row,"取消",win.destroy)

    def calibration(self):
        win,p=self.popup("录像校准 · 不会读取游戏界面",680)
        note(p,"先用一个片段核对画面",fg=GOLD,bold=True,size=12)
        note(p,"填视频原始像素 x,y,宽,高。小地图为正方形；其他框可填 off 禁用。留空使用按分辨率缩放的预设。")
        for key,caption in core.RECT_NAMES.items():
            field(p,caption,self.roi[key])
        note(p,"地图比例与投影",fg=GOLD,bold=True,size=11)
        for caption,var in (("地图 / 小地图",self.scale),("顺时针角度",self.rotation),
                            ("地图层",self.layer),("每秒采样",self.fps),("预览时刻（秒）",self.at)):
            field(p,caption,var,width=15)
        note(p,"比例 = 地图像素 / 小地图像素。角度可填 auto；层 -1 表示所有图层。默认值只是起点。")
        note(p,"改动仅影响这批学习参数，不会修改游戏窗口的采集框。画面布局不同的分 P 请分批处理。",size=9)
        def preview():
            clip=fd.askopenfilename(parent=win,title="选一个本地片段（不会联网）",filetypes=CLIP_FILTER)
            if not clip:
                return
            dest=self.new_temp(".png")
            cmd=core.preview_command(clip,self.at.get(),{k:v.get() for k,v in self.roi.items()},dest)
            def work(log,_):
                code=core.run_lines(cmd,log)
                if code or not dest.is_file():
                    raise ValueError("校准帧读取失败。请检查视频文件、时刻、矩形边界和 FFmpeg。")
                return dest
            self.submit("生成画面校准预览",work,self.preview)
            win.destroy()
        row=frame(p,pady=4)
        button(row,"选择录像并预览画框",preview,True)
        button(row,"保留设置并返回",win.destroy)
        button(row,"恢复默认框",lambda:[v.set("") for v in self.roi.values()])

    def preview(self,path):
        import math
        win,p=self.popup("核对采集框 · 视频原始像素",600)
        image=tk.PhotoImage(master=win,file=str(path))
        ratio=max(1,math.ceil(max(image.width()/(self.root.winfo_screenwidth()*.85),
                                  image.height()/(self.root.winfo_screenheight()*.65))))
        scaled=image.subsample(ratio)
        note(p,"旧框为参考。选中框的用途后在图上拖动，松手更新坐标；小地图会保持正方形。",fg=GOLD)
        choices=frame(p)
        mode=tk.StringVar(win,value="minimap")
        for name,caption in core.RECT_NAMES.items():
            ttk.Radiobutton(choices,text=caption,variable=mode,value=name).pack(side="left",padx=6)
        canvas=tk.Canvas(p,width=scaled.width(),height=scaled.height(),highlightthickness=0,bg=BG)
        canvas.pack(pady=6)
        canvas.image=scaled
        canvas.create_image(0,0,image=scaled,anchor="nw")
        result=tk.StringVar(win,value="按左键拖动需要调整的区域，原参数会保留到你画出有效矩形。")
        note(p,variable=result)
        start=[]
        def press(e):
            start[:]=[e.x,e.y]
        def draw(e,commit=False):
            if not start:
                return
            key=mode.get()
            try:
                box=core.drag_box(start,(e.x,e.y),ratio,(image.width(),image.height()),key)
            except ValueError as ex:
                result.set(str(ex))
                return
            x,y,w,h=box
            canvas.delete(key)
            canvas.create_rectangle(x/ratio,y/ratio,(x+w)/ratio,(y+h)/ratio,
                                    outline="#ffdb54",width=2,tags=(key,))
            value=",".join(map(str,box))
            result.set(core.RECT_NAMES[key]+"   "+value+("  已应用" if commit else ""))
            if commit:
                self.roi[key].set(value)
                start.clear()
        canvas.bind("<ButtonPress-1>",press)
        canvas.bind("<B1-Motion>",draw)
        canvas.bind("<ButtonRelease-1>",lambda e:draw(e,True))
        row=frame(p)
        button(row,"完成",win.destroy,True)
        button(row,"返回参数",lambda:(win.destroy(),self.calibration()))

    def smoke(self):
        for i in range(len(self.pages)):
            self.show(i)
            self.root.update_idletasks()
        self.select(range(1,32))
        assert len(self.table.get_children())==31 and "6:23:25" in self.summary.get()
        self.show(0)
        self.close()


def main():
    if sys.version_info<(3,11):
        raise RuntimeError("请使用 Python 3.11 或更新版本。Win64 完整包已包含 Python 运行环境。")
    if sys.argv[1:]==["--self-test"]:
        # No system changes, screen capture, browser launch or native subprocess.
        doc=core.load_catalog()
        if len(doc["parts"])!=31 or doc["duration"]!=23005:
            raise ValueError("内置分 P 目录不完整。")
        with tempfile.TemporaryDirectory() as d:
            linked,rest=core.review_page(core.demo_series(),Path(d)/"review.html")
            if len(linked)!=3 or rest:
                raise ValueError("合成示例不完整。")
        print("PASS: 31P / 23005 s; 3 synthetic review routes; no video, capture or network.")
        return 0
    if tk is None:
        raise RuntimeError("未找到 tkinter。请完整解压 Win64 包，或使用包含 Tcl/Tk 的 Python 3.11。")
    root=tk.Tk()
    app=App(root)
    if sys.argv[1:2]==["--page"]:
        import argparse
        parser=argparse.ArgumentParser()
        parser.add_argument("--page", type=int, choices=range(4), required=True)
        parser.add_argument("--series", type=Path)
        parser.add_argument("--map", type=Path)
        parser.add_argument("--part", type=int)
        params=parser.parse_args()
        if params.series:
            app.route.set(str(params.series))
            app.atlas.set(str(params.map or ""))
        if params.part in range(2,30):
            app.select((params.part,))
            app.table.selection_set(str(params.part))
            app.table.see(str(params.part))
            app.describe(str(params.part))
        app.show(params.page)
    if sys.argv[1:]==["--ui-smoke"]:
        app.smoke()
        print("PASS: four tkinter pages and catalog selection")
        return 0
    root.mainloop()
    return 0


if __name__=="__main__":
    try:
        raise SystemExit(main())
    except Exception as err:
        text=f"无法打开{TITLE}：{err}\n请完整解压便携包。仅体验演示可使用「一键体验演示模式.bat」。"
        if os.name=="nt":
            import ctypes
            ctypes.windll.user32.MessageBoxW(None,text,TITLE,0x10)
        elif sys.stderr:
            print(text,file=sys.stderr)
        raise SystemExit(1)
