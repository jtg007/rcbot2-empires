#!/usr/bin/env python3
"""Backward walking per match from walk-view/walk-backward log lines. Usage: python3 -I tools/walk_view.py RUN/server.log ..."""
import re,sys,collections
for f in sys.argv[1:]:
    t=collections.Counter(); ep=collections.defaultdict(list); n=0
    for l in open(f,errors='replace'):
        if '] walk-view ' in l:
            for k,v in re.findall(r'(\w+)=([\d.]+)',l.split('walk-view')[1]):
                if k!='userid': t[k]+=float(v)
        elif '] walk-backward ' in l:
            d=dict(re.findall(r'(\w+)=(\S+)',l)); n+=1
            ep[(d['look'],'seen'+d['seen'],'veh'+d['enemy_vehicle'],'sk'+d['skirmish'],'sh'+d['shaken'],'cov'+d['cover'],'ord'+d['order'])].append(float(d['secs']))
    print(f); print({k:round(v) for k,v in t.items()}, 'share %.1f%%'%(100*t['backward']/max(t['moving'],1)),'episodes',n)
    for k,v in sorted(ep.items(),key=lambda x:-sum(x[1]))[:14]: print('  %5.1fs n=%d max=%.1f'%(sum(v),len(v),max(v)),*k)
