"""Generate a small native smoke test from training visits only."""
from pathlib import Path
import argparse
import json
import numpy as np
import torch
from temporal_export import load

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('run',type=Path)
    p.add_argument('bundle',type=Path)
    args=p.parse_args()
    torch.set_num_threads(3)
    _,group,_=load(args.run.resolve())
    from regnet import precision,replay
    from regnet.samples import exposure
    from regnet.corpus import sha
    root=args.bundle
    def models(kind):
        def load_model(key):
            return precision.Engine(root/(key+'.'+kind+'.onnx'))
        return precision.SplitSegment(load_model('encoder'),load_model('decoder')),load_model('locator')
    fp=models('fp32')
    quant=models('trt-qdq')
    records=[]
    seen=set()
    for v in group('train'):
        session=v.row['session']
        if session in seen or len(v.states)!=8 or any(l['out_of_range'] for l in v.labels.values()):
            continue
        baseline=replay.predict(*fp,v,.5)
        candidate=replay.predict(*quant,v,.5)
        expected=[False,True,False,True,False,True,False]
        if any([d[2] for d in result]!=expected for result in (baseline,candidate)):
            raise RuntimeError('Calibration smoke visit has unexpected decisions: '+v.identity(0))
        seen.add(session)
        rgb=np.stack([[np.rint(exposure(im)*255).astype('uint8') for im in v.photos(i)] for i in range(8)])
        records.append(dict(rgb=rgb,A=[m['A'] for m in v.models],k=[m['k'] for m in v.models],
                            masks=[d[4]>=.5 for d in candidate],decisions=expected,
                            points=[d[3] for d in candidate],fp_points=[d[3] for d in baseline]))
        print(v.identity(0),flush=True)
        if len(seen)==4:
            break
    if not records:
        raise ValueError('No reference visits')
    np.savez_compressed(root/'reference.npz',**{k:np.stack([v[k] for v in records]) for k in records[0]})
    meta=json.loads((root/'export.json').read_bytes())
    meta['reference_sha256']=sha((root/'reference.npz').read_bytes())
    (root/'export.json').write_text(json.dumps(meta,indent=2))

if __name__=='__main__':
    main()
