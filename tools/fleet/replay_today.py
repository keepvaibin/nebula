#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""replay_today.py: the requests for the graphics card that fleet.py really had, played again with other orders of the queue (a simulation beside the
observed waits: `estimate x 0` is the order without the job's length and must come out as observed)."""
import json,glob
rows=[]
for f in glob.glob("D:/NebulaWork/v2-overhaul/builds/w8-fleet/attempts/*/attempt.json"):
    r=json.load(open(f,encoding="utf-8")); s=r["spans"]
    if "contend" in r["task"] or r["resources"]!=["gpu"] or not s.get("granted"): continue
    end=s.get("freed") or s.get("ended")
    if end: rows.append((s["asked"],end-s["granted"],r["class"],r["estimate_s"],r["limit_s"],s["granted"]-s["asked"],r["agent"]))
rows.sort()
C={"blocker":0,"check":30,"normal":600,"long":2700}
def sim(key):
    t=0;wait={};todo=list(enumerate(rows));q=[]
    while todo or q:
        while todo and todo[0][1][0]<=t: q.append(todo.pop(0))
        if not q: t=todo[0][1][0]; continue
        q.sort(key=lambda x:key(x[1])); i,r=q.pop(0); wait[i]=t-r[0]; t+=r[1]+.3
    return wait
def show(n,w):
    for k in ("check","long"):
        v=sorted(w[i] for i,r in enumerate(rows) if r[2]==k)
        print("%-26s %-6s n=%d p50 %.1f p95 %.1f max %.1f"%(n,k,len(v),v[len(v)//2],v[int(len(v)*.95)],v[-1]),end="   ")
    v=sorted(w[i] for i,r in enumerate(rows) if r[2]=="check" and r[3]<=30); print("est<=30: n=%d p95 %.1f max %.1f"%(len(v),v[int(len(v)*.95)],v[-1]))
show("observed",{i:r[5] for i,r in enumerate(rows)})
for k in (0,1,2,4,8): show("simulated, estimate x %d"%k,sim(lambda r:r[0]+C[r[2]]+k*min(r[3],600)))
h=sorted(r[1] for r in rows); print("holds p95 %.0f max %.0f; over 60 s: %d of %d"%(h[int(len(h)*.95)],h[-1],sum(x>60 for x in h),len(h)))
