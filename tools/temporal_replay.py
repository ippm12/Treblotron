"""Drive the actual Treblotron server on validation visits. Never pass annotations to C++."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import subprocess
import numpy as np
import cv2
import torch
from temporal_export import load

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('run',type=Path)
    p.add_argument('server',type=Path)
    p.add_argument('out',type=Path)
    p.add_argument('--int8',action='store_true')
    p.add_argument('--noisy',action='store_true')
    p.add_argument('--hold',action='store_true',help='Repeat each still to check three-frame confirmation')
    args=p.parse_args()
    torch.set_num_threads(3)
    cv2.setNumThreads(2)
    _,group,_=load(args.run.resolve())
    from regnet import replay
    from triage.geometry import score
    from check import CAMS,POS
    visits=group('val')
    out=args.out.resolve()
    out.mkdir(parents=True,exist_ok=True)
    tag=('both8' if args.int8 else 'fp32')+('-noisy' if args.noisy else '-clean')
    name='cpp-'+tag+('-hold' if args.hold else '')
    manifest=out/(name+'.txt')
    copies=4 if args.hold else 1
    with manifest.open('w',encoding='utf8') as f:
        print('TEMPORAL_V1',len(visits),file=f)
        for v in visits:
            print(copies*len(v.states),file=f)
            for model in v.models:
                print(*np.asarray(model['A']).reshape(-1),model['k'],file=f)
            for i,state in enumerate(v.states):
                images=replay.observation(v,i,args.noisy) # also verifies hashes
                paths=[]
                for camera,image in zip(CAMS,images,strict=True):
                    path=v.folder/state['id']/(camera+'.png')
                    if args.noisy:
                        path=out/'noise'/v.identity(i)/(camera+'.png')
                        path.parent.mkdir(parents=True,exist_ok=True)
                        if not cv2.imwrite(str(path),cv2.cvtColor(image,cv2.COLOR_RGB2BGR),[cv2.IMWRITE_PNG_COMPRESSION,1]):
                            raise IOError(path)
                    paths.append(json.dumps(path.as_posix(),ensure_ascii=False))
                for j in range(copies):
                    print(v.identity(i)+'#'+str(j),*paths,file=f)
    env=dict(os.environ,TREBLOTRON_DETECTOR='int8' if args.int8 else 'temporal')
    log=out/(name+'.log')
    with log.open('wb') as handle:
        subprocess.run([args.server,'--confirm','3' if args.hold else '1','--replay-visits',manifest],
                       env=env,stdout=handle,stderr=subprocess.STDOUT,check=True)
    data={}
    for line in log.read_text(errors='replace').splitlines():
        if not line.startswith('VISIT '):
            continue
        _,key,n,x,y,t=line.split()
        data[key]=(int(n),[float(x),float(y)],float(t))
    reference=json.loads((out/(tag+'.json')).read_bytes())['rows']
    counts=Counter()
    errors=[]
    times=[]
    drift=[]
    rows={}
    for v in visits:
        for i,state in enumerate(v.states):
            key=v.identity(i)
            observations=[data[key+'#'+str(j)] for j in range(copies)]
            hits=[j for j,(n,_,_) in enumerate(observations) if n]
            if i==0:
                if hits: raise ValueError('seed trigger')
                continue
            times.extend(t for n,xy,t in observations)
            label=v.labels[i]
            truth=label['event'] in POS
            if label['out_of_range']: continue
            counts['TP' if truth and hits else 'FN' if truth else 'FP' if hits else 'TN']+=1
            counts['duplicate']+=max(0,len(hits)-1)
            counts['early']+=int(bool(args.hold and hits and hits[0]<2))
            counts['decision_drift']+=int(bool(hits)!=reference[key]['accepted'])
            if hits and truth:
                xy=observations[hits[0]][1]
                target=v.xy(i)
                before=reference[key]['peak']
                drift.append(float(np.linalg.norm(np.subtract(xy,before))))
                errors.append(float(np.linalg.norm(np.subtract(xy,target))))
                bed=score(xy)[0]
                counts['wrong_bed']+=int(bed!=score(target)[0])
                counts['bed_drift']+=int(bed!=score(before)[0])
                rows[key]=dict(predicted=bed,target=score(target)[0],xy=xy,drift=drift[-1])
    result=dict(counts=dict(counts),ms=replay.stats(times),error=replay.stats(errors),drift=replay.stats(drift))
    print(name,result,flush=True)
    (out/(name+'.json')).write_text(json.dumps(dict(result,rows=rows),indent=2))
    if any(counts[k] for k in ('duplicate','early','decision_drift','bed_drift')):
        raise RuntimeError('C++ and reference decisions diverged. Check '+str(log))

if __name__=='__main__':
    main()
