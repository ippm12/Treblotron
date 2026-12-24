"""Seal a labeled training smoke test and optionally a separate validation replay."""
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
    p.add_argument('--validation',type=Path,help='Also write the full validation set outside the model bundle')
    args=p.parse_args()
    torch.set_num_threads(3)
    _,group,trained=load(args.run.resolve())
    from check import POS
    from regnet import precision,replay
    from regnet.samples import exposure,reduced
    from regnet.corpus import sha
    root=args.bundle
    meta=json.loads((root/'export.json').read_bytes())
    if json.loads((root/'origin.json').read_bytes())['models']!=trained['models']:
        raise ValueError('Checkpoint and model bundle differ')

    def models(kind):
        def load_model(key):
            path=root/(key+'.'+kind+'.onnx')
            if sha(path.read_bytes())!=meta[key]['files'][path.name]:
                raise ValueError('Changed model '+str(path))
            return precision.Engine(path)
        return precision.SplitSegment(load_model('encoder'),load_model('decoder')),load_model('locator')
    fp=models('fp32')
    quant=models('trt-qdq')

    def record(v):
        # Never use agreement between models to select examples or set targets.
        if len(v.states)!=8 or any(l['out_of_range'] for l in v.labels.values()):
            raise ValueError('Expected a complete in-range visit: '+v.identity(0))
        labels=[v.labels[i] for i in range(1,8)]
        expected=[l['event'] in POS for l in labels]
        if sum(expected)!=3 or any(l['event'] not in (*POS,'repeat') for l in labels):
            raise ValueError('Unexpected collection events: '+v.identity(0))
        baseline=replay.predict(*fp,v,.5)
        candidate=replay.predict(*quant,v,.5)
        rgb=np.stack([[np.rint(exposure(im)*255).astype('uint8') for im in v.photos(i)] for i in range(8)])
        print(v.identity(0),flush=True)
        return dict(rgb=rgb,A=[m['A'] for m in v.models],k=[m['k'] for m in v.models],
                    visit_id=v.identity(0).rsplit('/',1)[0],decisions=expected,
                    reviewed=[l['triage']['status']=='Looks good' for l in labels],
                    targets=[v.xy(i) if hit else [0.,0.] for i,hit in enumerate(expected,1)],
                    target_masks=[reduced(v.mask(i))>=.5 for i in range(1,8)],
                    fp_masks=[d[4]>=.5 for d in baseline],fp_decisions=[d[2] for d in baseline],
                    points=[d[3] for d in candidate],fp_points=[d[3] for d in baseline])

    def save(path,records):
        if not records or path.suffix!='.npz':
            raise ValueError('Expected visits and an .npz destination')
        np.savez_compressed(path,**{k:np.stack([v[k] for v in records]) for k in records[0]})
        return sha(path.read_bytes())

    records=[]
    seen=set()
    for v in group('train'):
        session=v.row['session']
        if session in seen or len(v.states)!=8 or any(l['out_of_range'] for l in v.labels.values()):
            continue
        records.append(record(v))
        seen.add(session)
        if len(seen)==4:
            break
    if len(records)!=4:
        raise ValueError('Expected four reference sessions')
    meta['reference_sha256']=save(root/'reference.npz',records)
    meta.pop('validation_sha256',None)
    if args.validation:
        if args.validation.resolve()==(root/'reference.npz').resolve():
            raise ValueError('Use a separate validation file')
        meta['validation_sha256']=save(args.validation,[record(v) for v in group('val')])
    (root/'export.json').write_text(json.dumps(meta,indent=2))


if __name__=='__main__':
    main()
