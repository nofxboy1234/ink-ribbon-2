#!/usr/bin/env python3
"""Measure procedural wall coverage against the aligned reference edges."""
import cv2, numpy as np, sys
from pathlib import Path
ROOT=Path(__file__).resolve().parent.parent
for key,name in [('1f','re2-library-1f.lvl'),('2f','re2-library-2f.lvl'),('3f','re2-library.lvl')]:
    ref=cv2.imread(str(ROOT/f'docs/re2-overhaul/ref/aligned_{key}.png'))
    gray=cv2.cvtColor(ref,cv2.COLOR_BGR2GRAY)
    edges=cv2.Canny(gray,25,70)
    h=cv2.morphologyEx(edges,cv2.MORPH_OPEN,np.ones((1,25),np.uint8))
    v=cv2.morphologyEx(edges,cv2.MORPH_OPEN,np.ones((25,1),np.uint8))
    edges=cv2.bitwise_or(h,v)
    walls=np.zeros_like(edges)
    for line in (ROOT/'levels'/name).read_text().splitlines():
        if not line.startswith('wall '): continue
        p=line.split(); x1,y1,x2,y2=map(float,p[3:7])
        a=(int(round(x1*3+1280)),int(round(y1*3+1200)))
        b=(int(round(x2*3+1280)),int(round(y2*3+1200)))
        cv2.line(walls,a,b,255,1)
    near=cv2.dilate(edges,np.ones((7,7),np.uint8))
    hit=cv2.countNonZero(cv2.bitwise_and(walls,near))
    total=cv2.countNonZero(walls)
    ref_near=cv2.dilate(walls,np.ones((7,7),np.uint8))
    covered=cv2.countNonZero(cv2.bitwise_and(edges,ref_near))
    etotal=cv2.countNonZero(edges)
    print(f"{key}: wall_precision={hit/total:.3f} edge_recall={covered/etotal:.3f} walls_px={total} edges_px={etotal}")
