"""Build the temporal model bundle from a sealed two-stage Clean run."""
import argparse
import json
import sys
from pathlib import Path
import torch

def fold_locator_shapes(bundle):
    """OpenCV DNN rejects the empty shape slice produced by torch.flatten."""
    import hashlib
    import onnxruntime as ort
    import tempfile
    model=bundle/'locator.fp32.onnx'
    manifest=bundle/'export.json'
    meta=json.loads(manifest.read_bytes())
    with tempfile.TemporaryDirectory(dir=bundle) as tmp:
        folded=Path(tmp)/model.name
        options=ort.SessionOptions()
        options.graph_optimization_level=ort.GraphOptimizationLevel.ORT_ENABLE_BASIC
        options.optimized_model_filepath=str(folded)
        ort.InferenceSession(str(model),options,providers=['CPUExecutionProvider'])
        folded.replace(model)
    meta['locator']['files'][model.name]=hashlib.sha256(model.read_bytes()).hexdigest()
    manifest.write_text(json.dumps(meta,indent=2))

def load(run):
    sys.path.insert(0,str(run.parents[1]))
    from regnet.corpus import Visit,sha,json_sha
    from regnet.network import Pipeline
    plan=json.loads((run/'plan.json').read_bytes())
    trained=json.loads((run/'trained.json').read_bytes())
    index=json.loads((run/'data/handoff.json').read_bytes())
    if json_sha(plan)!=trained['plan'] or json_sha(index)!=plan['seal']:
        raise ValueError('run seal mismatch')
    net=Pipeline(False).eval()
    for name in ('segmenter','locator'):
        p=run/(name+'.pt')
        if sha(p.read_bytes())!=trained['models'][name]['sha256']:
            raise ValueError('checkpoint mismatch')
        getattr(net,name).load_state_dict(torch.load(p,map_location='cpu',weights_only=True)['model'],strict=True)
    selected={(r['session'],r['visit']):r['split'] for r in plan['assignment']}
    def group(split):
        if split not in ('train','val'):
            raise ValueError(split)
        return [Visit(run/'data',dict(v,native=True,split=split),experiment=True)
                for v in index['visits'] if selected.get((v['session'],v['visit']))==split]
    return net,group,trained

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run',type=Path)
    parser.add_argument('out',type=Path)
    args=parser.parse_args()
    torch.set_num_threads(4)
    net,group,trained=load(args.run.resolve())
    from regnet.precision import export
    report=export(net,group('train'),args.out,limit=56)
    fold_locator_shapes(args.out)
    (args.out/'origin.json').write_text(json.dumps(dict(run=args.run.name,models=trained['models']),indent=2))
