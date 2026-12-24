"""Compare actual portable Q/DQ exports on the sealed validation split."""
import argparse
import json
import torch
import cv2
from pathlib import Path
from temporal_export import load

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('run',type=Path)
    p.add_argument('bundle',type=Path)
    p.add_argument('--modes',nargs='+',default=['both8','fp32','segmenter8','locator8'])
    args=p.parse_args()
    torch.set_num_threads(3)
    cv2.setNumThreads(2)
    _,group,_=load(args.run.resolve())
    from regnet import replay,precision
    from regnet.corpus import sha
    visits=group('val')
    meta=json.loads((args.bundle/'export.json').read_bytes())
    def engine(name,precision_type):
        precision_type='trt-qdq' if precision_type=='int8' else precision_type
        path=args.bundle/f'{name}.{precision_type}.onnx'
        if sha(path.read_bytes())!=meta[name]['files'][path.name]:
            raise ValueError(path)
        return precision.Engine(path)
    for mode in args.modes:
        s,l=precision.MODES[mode]
        pair=(precision.SplitSegment(engine('encoder',s),engine('decoder',s)),engine('locator',l))
        for noisy in (False,True):
            result=replay.evaluate(pair,visits,.5,noisy=noisy)
            name=mode+('-noisy' if noisy else '-clean')
            (args.bundle/(name+'.json')).write_text(json.dumps(result,indent=2))
            print(name,result['counts'],result['accepted_tip_error_px'],flush=True)

if __name__=='__main__':
    main()
