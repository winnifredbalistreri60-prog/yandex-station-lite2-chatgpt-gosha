import numpy as np
SIZE=20672
window=np.hanning(512).astype('f')
f=np.linspace(0,8000,257)
m=700*(np.exp(np.linspace(np.log(1+80/700),np.log(1+7500/700),34))-1)
mel=np.maximum(0,np.minimum((f[:,None]-m[:-2])/(m[1:-1]-m[:-2]),(m[2:]-f[:,None])/(m[2:]-m[1:-1]))).astype('f')
def feat(x):
 s=np.lib.stride_tricks.sliding_window_view(x,512,axis=-1)[...,::320,:]*window
 return (np.abs(np.fft.rfft(s,axis=-1))**2).astype('f')@mel
def norm(p):
 y=np.log(np.maximum(p,p.max(axis=(-2,-1),keepdims=True)*1e-7+1e-14))
 return (y-y.mean(axis=(-2,-1),keepdims=True))/(y.std(axis=(-2,-1),keepdims=True)+.2)
