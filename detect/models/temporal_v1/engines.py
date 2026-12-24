"""Build and verify all three temporal TensorRT INT8 plans together."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import numpy as np

ROOT=Path(__file__).resolve().parent
PLANS=ROOT/'engines'
NAMES=('encoder','decoder','locator')
spec=importlib.util.spec_from_file_location('trt_helpers',ROOT.parent/'trt_helpers.py')
helpers=importlib.util.module_from_spec(spec)
spec.loader.exec_module(helpers)

def graph(name):
    return ROOT/(name+'.trt-qdq.onnx')

def plan(name):
    return PLANS/(name+'.int8.plan')

def check_files(meta):
    for path,digest in [(graph(n),meta[n]['files'][graph(n).name]) for n in NAMES]+[
            (ROOT/'reference.npz',meta['reference_sha256'])]:
        if hashlib.sha256(path.read_bytes()).hexdigest()!=digest:
            raise ValueError('Changed file '+str(path))

class Native:
    def __init__(self,name,inputs):
        import tensorrt as trt
        self.logger=trt.Logger(trt.Logger.WARNING)
        self.runtime=trt.Runtime(self.logger)
        self.engine=e=self.runtime.deserialize_cuda_engine(plan(name).read_bytes())
        if e is None:
            raise RuntimeError('Cannot deserialize '+name)
        self.context=e.create_execution_context()
        self.cuda=helpers.Cuda()
        self.ptr={}
        self.buffers={}
        self.outputs=[]
        self.inputs=inputs
        for i in range(e.num_io_tensors):
            key=e.get_tensor_name(i)
            shape=tuple(e.get_tensor_shape(key))
            if (e.get_tensor_dtype(key)!=trt.float32 or e.get_tensor_format(key)!=trt.TensorFormat.LINEAR
                    or e.get_tensor_location(key)!=trt.TensorLocation.DEVICE):
                raise ValueError('Expected linear FP32 device I/O '+key)
            if e.get_tensor_mode(key)==trt.TensorIOMode.INPUT:
                if list(shape)!=inputs[key]:
                    raise ValueError('Unexpected shape '+key)
            else:
                self.outputs.append(key)
            buf=self.buffers[key]=np.empty(shape,np.float32)
            self.ptr[key]=self.cuda.alloc(buf.nbytes)
        if set(self.ptr)-set(self.outputs)!=set(inputs):
            raise ValueError('Missing inputs')
    def __call__(self,values):
        if set(values)!=set(self.inputs):
            raise ValueError('Wrong arguments')
        for key,x in values.items():
            if x.shape!=self.buffers[key].shape:
                raise ValueError('Wrong shape '+key)
            self.cuda.upload(self.ptr[key],np.ascontiguousarray(x,dtype=np.float32))
        if not self.context.execute_v2(list(self.ptr.values())):
            raise RuntimeError('TensorRT inference failed')
        for key in self.outputs:
            self.cuda.download(self.ptr[key],self.buffers[key])
        return {k:self.buffers[k].copy() for k in self.outputs}
    def close(self):
        for ptr in self.ptr.values():
            self.cuda.free(ptr)

class Cpu:
    def __init__(self,name,inputs):
        import onnxruntime as ort
        opts=ort.SessionOptions()
        opts.intra_op_num_threads=3
        self.session=ort.InferenceSession(str(graph(name)),opts,providers=['CPUExecutionProvider'])
        if {s.name:s.shape for s in self.session.get_inputs()}!=inputs:
            raise ValueError('Input manifest mismatch')
    def __call__(self,values):
        return dict(zip([s.name for s in self.session.get_outputs()],self.session.run(None,values)))
    def close(self):
        pass

def grids(A,k):
    y,x=np.mgrid[:720,:720]
    q=(np.stack((x,y),axis=-1)+.5)*(896/720)-448.5
    h=np.concatenate((q/290,np.ones((720,720,1))),axis=-1)@np.linalg.inv(A).T
    u=h[:,:,:2]/h[:,:,2:]
    b=k*(u*u).sum(axis=-1,keepdims=True)
    t=np.ones_like(b)
    for _ in range(5):
        t-=(t+b*t**3-1)/(1+3*b*t*t)
    p=640*t*u+[640,360]
    p=np.where(abs(t+b*t**3-1)<1e-5,p,-100)
    return [((p+.5)/factor-.5).astype('f') for factor in (4,8)]

def warp(array,grid):
    import cv2
    return np.stack([cv2.remap(plane,grid,None,cv2.INTER_LINEAR) for plane in array])

def region(point):
    """Match DartBoardGeometry::Template and the trainer's blade boundaries."""
    x,y=np.asarray(point)-360.
    radius=np.hypot(x,y)/290.
    half=5./170.
    rings=(.037,.094,.6055-half,.6055+half,.9765-half,.9765+half)
    order=(20,1,18,4,13,6,10,15,2,17,3,19,7,16,8,11,14,9,12,5)
    wedge=order[int(((np.degrees(np.arctan2(x,-y))+9)%360)//18)%20]
    return ('inner bull','outer bull',f'inner single {wedge}',f'treble {wedge}',
            f'outer single {wedge}',f'double {wedge}','outside double')[np.searchsorted(rings,radius)]


def replay(models,rgb_visits,matrices,radial):
    """Only camera data and model outputs can influence the next prediction."""
    enc,dec,loc=models
    y,x=np.mgrid[:360,:360]
    board=((np.stack((x,y),axis=-1)+.5)*(896/360)-88.5).astype('f')
    shape=rgb_visits.shape[:2]
    decisions=np.zeros((shape[0],shape[1]-1),bool)
    points=np.zeros((*decisions.shape,2))
    masks=np.zeros((*decisions.shape,3,90,160),bool)
    for v,images in enumerate(rgb_visits):
        maps=[grids(A,k) for A,k in zip(matrices[v],radial[v])]
        prior=np.zeros((3,3,90,160),np.float32)
        tips=np.zeros((1,3,360,360),np.float32)
        slot=0
        anchor=None
        for i,image in enumerate(images):
            rgb=image.astype('f')/255
            live=enc({'rgb':rgb})
            if any(not np.isfinite(a).all() for a in live.values()):
                raise RuntimeError(f'Non-finite encoder output at visit {v}, frame {i}')
            if anchor is None:
                anchor=live
                continue
            args={'prior':prior,**{'live_'+n:a for n,a in live.items()},**{'ref_'+n:a for n,a in anchor.items()}}
            logits=dec(args)['mask_logits']
            prob=1/(1+np.exp(-np.clip(logits,-80,80)))
            ctx=np.stack([warp(m,g[1]) for m,g in zip(np.concatenate((prob,prior),1),maps)])
            masked=np.stack([warp(a,g[0]) for a,g in zip(rgb,maps)])*ctx[:,:1]
            result=loc({'rgb':masked[None],'context':ctx[None],'tips':tips})
            if any(not np.isfinite(a).all() for a in [logits,*result.values()]):
                raise RuntimeError(f'Non-finite output at visit {v}, frame {i}')
            masks[v,i-1]=prob[:,0]>=.5
            if result['event'].item()<0:
                continue
            decisions[v,i-1]=True
            heat=result['heat'][0]
            r,c=np.unravel_index(heat.argmax(),heat.shape)
            sl=np.s_[max(0,r-2):r+3,max(0,c-2):c+3]
            w=np.exp(heat[sl]-heat[r,c])
            point=(board[sl]*w[:,:,None]).sum(axis=(0,1))/w.sum()
            points[v,i-1]=point
            prior[:,slot]=prob[:,0]
            tips[0,slot]=np.exp(-np.square(board-point).sum(axis=-1)/50)
            anchor=live
            slot=(slot+1)%len(tips[0])
        if len(rgb_visits)>4:
            print(f'Replayed {v+1}/{len(rgb_visits)} visits',flush=True)
    return decisions,points,masks


def assess(data,predictions,smoke):
    """Measure both pipelines against the same annotations, including pending drafts."""
    decisions,points,masks=predictions
    truth=data['decisions']
    hit=truth & decisions
    fp=data['fp_points']
    targets=data['targets']
    expected=data['target_masks']
    fp_masks=data['fp_masks']
    if (truth.shape!=decisions.shape or truth.shape[1]!=7 or not len(truth)
            or not np.all(truth.sum(axis=1)==3) or targets.shape!=points.shape
            or fp.shape!=points.shape or expected.shape!=masks.shape or fp_masks.shape!=masks.shape
            or not all(np.isfinite(a).all() for a in (targets,fp,points))):
        raise ValueError('Incomplete or invalid labeled reference')
    failures=[]
    def check(condition,message):
        if not condition:
            failures.append(message)

    def iou(pred):
        axes=(2,3,4)
        return (pred&expected).sum(axis=axes)/np.maximum(1,(pred|expected).sum(axis=axes))

    def distance(a,b):
        return np.linalg.norm(a-b,axis=-1)

    def frame(v,j):
        return f'Visit {v}, frame {j+1} ({data["visit_id"][v]})'

    overlaps,base=iou(masks),iou(fp_masks)
    error,baseline=distance(points,targets),distance(fp,targets)
    drift=distance(points,data['points'])
    fp_drift=distance(points,fp)
    n=int(truth.sum())
    print(f'{len(truth)} visits, {n} throws ({data["reviewed"][truth].sum()} reviewed), '
          f'{(~truth).sum()} repeats. Missed {np.sum(truth & ~decisions)}, '
          f'false positives {np.sum(~truth & decisions)}.')
    for v,j in np.argwhere(decisions!=truth):
        failures.append(frame(v,j)+(' missed dart' if truth[v,j] else ' false positive'))
    check(np.array_equal(data['fp_decisions'],truth),'FP32 reference has event errors')
    correct=fp_correct=0
    for v,j in np.argwhere(truth):
        label=region(targets[v,j])
        ref=region(fp[v,j])
        actual=region(points[v,j]) if decisions[v,j] else 'missed'
        correct+=int(actual==label)
        fp_correct+=int(ref==label)
        key=frame(v,j)
        if actual!=label and decisions[v,j]:
            msg=f'{key} predicted {actual}, label {label}, FP32 {ref}'
            if smoke or ref==label:
                failures.append(msg)
            else:
                print('Existing FP32 region error:',msg)
        check(overlaps[v,j]>=base[v,j]-.10,
              f'{key} mask IoU {overlaps[v,j]:.3f} vs FP32 {base[v,j]:.3f}')
        if not decisions[v,j]:
            continue
        check(error[v,j]<=min(10.,baseline[v,j]+5.),
              f'{key} tip error {error[v,j]:.3f} px vs FP32 error {baseline[v,j]:.3f} px')
        if drift[v,j]>3 or fp_drift[v,j]>6:
            print(f'Diagnostic: {key} {actual}, label {label}, error {error[v,j]:.3f} px, '
                  f'FP32 error {baseline[v,j]:.3f} px, drift vs INT8 {drift[v,j]:.3f} px, '
                  f'vs FP32 {fp_drift[v,j]:.3f} px')
    print(f'Correct regions {correct}/{n} (FP32 {fp_correct}/{n}).')
    check(correct>=.95*n,'Region accuracy below 95%')
    mean,fp_mean=overlaps[truth].mean(),base[truth].mean()
    print(f'Mean mask IoU against labels {mean:.4f} (FP32 {fp_mean:.4f}).')
    check(mean>=max(.80,fp_mean-.02),'Mean mask IoU below 80% or down over 2 percentage points')
    if hit.any():
        for name,stat,limit in [('mean',np.mean,.5),('p95',lambda x: np.percentile(x,95),1.25)]:
            actual,ref=stat(error[hit]),stat(baseline[hit])
            print(f'Tip error {name} {actual:.3f} px (FP32 {ref:.3f} px).')
            check(actual<=ref+limit,f'{name} tip error increased by more than {limit} px')
        print(f'Max tip error {error[hit].max():.3f} px. Diagnostic max drift vs '
              f'INT8 {drift[hit].max():.3f} px, vs FP32 {fp_drift[hit].max():.3f} px.')
    for reason in failures:
        print('FAIL:',reason)
    return failures


def verify(models,path,smoke):
    print('Checking',path.name,flush=True)
    with np.load(path,allow_pickle=False) as archive:
        # Load each compressed array only once, even for large validation runs.
        predictions=replay(models,archive['rgb'],archive['A'],archive['k'])
        data={k:archive[k] for k in archive.files if k not in ('rgb','A','k')}
    return assess(data,predictions,smoke)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=['build','verify','check-onnx'])
    p.add_argument('--workspace-mb',type=int,default=2048)
    p.add_argument('--validation',type=Path,help='Also check the sealed validation replay')
    args=p.parse_args()
    native=args.action!='check-onnx'
    if native:
        PLANS.mkdir(exist_ok=True)
        for n in NAMES:
            helpers.receipt_path(plan(n)).unlink(missing_ok=True)
    meta=json.loads((ROOT/'export.json').read_bytes())
    check_files(meta)
    if args.validation and hashlib.sha256(args.validation.read_bytes()).hexdigest()!=meta.get('validation_sha256'):
        raise ValueError('Validation set does not match this bundle')
    if args.action=='build':
        import tensorrt as trt
        for n in NAMES:
            print('Building INT8',n,flush=True)
            helpers.build_engine(graph(n),plan(n),args.workspace_mb,trt)
    models=[]
    try:
        for n in NAMES:
            models.append((Native if native else Cpu)(n,meta[n]['inputs']))
        failures=verify(models,ROOT/'reference.npz',smoke=True)
        if args.validation:
            failures+=verify(models,args.validation,smoke=False)
        if failures:
            raise RuntimeError(f'Accuracy verification failed ({len(failures)} checks). See FAIL lines above.')
        print('All requested accuracy checks passed.')
    finally:
        for model in models:
            model.close()
    if native:
        for n in NAMES:
            helpers.write_receipt(plan(n),graph(n),version=2)
        print('All three INT8 plans verified.')

if __name__=='__main__':
    main()
