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
spec=importlib.util.spec_from_file_location('trt_helpers',ROOT.parent/'regnetx_fast'/'engines.py')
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

def verify(models):
    enc,dec,loc=models
    data=np.load(ROOT/'reference.npz')
    y,x=np.mgrid[:360,:360]
    board=((np.stack((x,y),axis=-1)+.5)*(896/360)-88.5).astype('f')
    checks=[]
    for v in range(len(data['rgb'])):
        maps=[grids(A,k) for A,k in zip(data['A'][v],data['k'][v])]
        prior=np.zeros((3,3,90,160),np.float32)
        tips=np.zeros((1,3,360,360),np.float32)
        slot=0
        anchor=None
        for i,image in enumerate(data['rgb'][v]):
            rgb=image.astype('f')/255
            live=enc({'rgb':rgb})
            if anchor is None:
                anchor=live
                continue
            args={'prior':prior,**{'live_'+n:a for n,a in live.items()},**{'ref_'+n:a for n,a in anchor.items()}}
            logits=dec(args)['mask_logits']
            prob=1/(1+np.exp(-np.clip(logits,-80,80)))
            ctx=np.stack([warp(m,g[1]) for m,g in zip(np.concatenate((prob,prior),1),maps)])
            masked=np.stack([warp(a,g[0]) for a,g in zip(rgb,maps)])*ctx[:,:1]
            result=loc({'rgb':masked[None],'context':ctx[None],'tips':tips})
            if any(not np.isfinite(a).all() for a in [*live.values(),logits,*result.values()]):
                raise RuntimeError('Non-finite output')
            accepted=bool(result['event'].item()>=0)
            if accepted!=data['decisions'][v,i-1]:
                raise RuntimeError(f'Event mismatch at visit {v}, frame {i}')
            if not accepted:
                continue
            m=prob[:,0]>=.5
            expected=data['masks'][v,i-1]
            iou=float((m&expected).sum()/max(1,(m|expected).sum()))
            heat=result['heat'][0]
            r,c=np.unravel_index(heat.argmax(),heat.shape)
            sl=np.s_[max(0,r-2):r+3,max(0,c-2):c+3]
            w=np.exp(heat[sl]-heat[r,c])
            point=(board[sl]*w[:,:,None]).sum(axis=(0,1))/w.sum()
            drift=float(np.linalg.norm(data['points'][v,i-1]-point))
            fp=float(np.linalg.norm(data['fp_points'][v,i-1]-point))
            if iou<.9 or drift>3 or fp>6:
                raise RuntimeError(f'Visit {v}, frame {i}: IoU {iou}, INT8 drift {drift}, FP32 drift {fp}')
            checks.append((iou,drift,fp))
            prior[:,slot]=prob[:,0]
            tips[0,slot]=np.exp(-np.square(board-point).sum(axis=-1)/50)
            anchor=live
            slot+=1
    print(f"{data['decisions'].size} decisions passed, {len(checks)} positive. "
          f"Min mask IoU {min(c[0] for c in checks):.4f}, max tip drift "
          f"{max(c[1] for c in checks):.3f} px vs INT8, {max(c[2] for c in checks):.3f} px vs FP32.")

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=['build','verify','check-onnx'])
    p.add_argument('--workspace-mb',type=int,default=2048)
    args=p.parse_args()
    native=args.action!='check-onnx'
    if native:
        PLANS.mkdir(exist_ok=True)
        for n in NAMES:
            helpers.receipt_path(plan(n)).unlink(missing_ok=True)
    meta=json.loads((ROOT/'export.json').read_bytes())
    check_files(meta)
    if args.action=='build':
        import tensorrt as trt
        for n in NAMES:
            print('Building INT8',n,flush=True)
            helpers.build_engine(graph(n),plan(n),args.workspace_mb,trt)
    models=[]
    try:
        for n in NAMES:
            models.append((Native if native else Cpu)(n,meta[n]['inputs']))
        verify(models)
    finally:
        for model in models:
            model.close()
    if native:
        for n in NAMES:
            helpers.write_receipt(plan(n),graph(n))
        print('All three INT8 plans verified.')

if __name__=='__main__':
    main()
