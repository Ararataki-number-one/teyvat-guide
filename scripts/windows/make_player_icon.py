#!/usr/bin/env python3
"""Generate the original red/gold portable startup icon; Python/Pillow is build-only."""
from pathlib import Path
from PIL import Image, ImageDraw

P=4
S=64
im=Image.new("RGBA",(P*S,P*S))
d=ImageDraw.Draw(im)
def xy(*pairs):
    return [(round(x*P),round(y*P)) for x,y in pairs]
def ellipse(box,c,out=None,w=1):
    d.ellipse(tuple(round(v*P) for v in box),fill=c,outline=out,width=round(P*w))
def poly(c,*p):
    d.polygon(xy(*p),fill=c)
def line(c,w,*p):
    d.line(xy(*p),fill=c,width=round(P*w),joint="curve")

ellipse((1,1,63,63),"#31161d","#fdc777",1.9)
ellipse((3,3,61,61),"#4f1e27")
for s in (-1,1):
    def side(p): return [(32+s*x,y) for x,y in p]
    poly("#e58c58",*side([(9,24),(12,20),(14,10),(17,5),(19,9),(22,18),(22,28),(17,33)]))
    poly("#d85043",*side([(12,24),(14,16),(17,8),(17,14),(20,23),(18,28)]))
    poly("#a94b41",*side([(15,29),(24,24),(27,28),(25,36),(18,39)]))
    poly("#f3a178",*side([(18,29),(24,26),(24,31),(20,34)]))
ellipse((11,19,53,52),"#7a302e","#efaf65",1)
ellipse((15,20,49,50),"#ae4940")
ellipse((20,33,44,52),"#f0ac77")
ellipse((22,34,42,49),"#f5bd88")
for xc in (22,42):
    ellipse((xc-2.3,26,xc+2.3,32),"#32161d")
    ellipse((xc-3,33,xc+3,35.8),"#f58a78")
for xc in (28.3,35.7):
    ellipse((xc-1.5,38,xc+1.5,41),"#813a34")
line("#813a34",1,(29,44),(32,45),(35,44))
ellipse((27.7,48,36.3,56.5),"#ffc75a","#7a4829",.9)
ellipse((29,49.5,34,54),"#ffdc86")
line("#875627",.8,(29,54),(35,54))
im.save(Path(__file__).with_name("player_icon.ico"),sizes=[(16,16),(24,24),(32,32),(48,48),(64,64)])
