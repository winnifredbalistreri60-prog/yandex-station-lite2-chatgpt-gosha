from features import *
import glob,random,os
r=np.random.default_rng(3584);random.seed(47)
def sample(x,y):
 speed=r.uniform(.76,1.28)
 x=np.interp(np.arange(0,len(x),speed),np.arange(len(x)),x).astype('f')
 if y==2 and len(x)>SIZE-1600:x=x[-(SIZE-1600):]
 if y==1 and len(x)>13600:x=x[:13600]
 a=np.zeros(SIZE,dtype='f')
 end=r.integers(0,5200 if y==1 else 2600) if y else r.integers(-min(6000,len(x)//2),10500)
 l=min(len(x)+min(end,0),SIZE-max(end,0))
 a[SIZE-max(end,0)-l:SIZE-max(end,0)]=x[len(x)-max(0,-end)-l:len(x)-max(0,-end)]
 if r.random()<.85:
  for _ in range(7):
   d=r.integers(50,3200);a[d:]+=r.uniform(-.45,.45)*np.exp(-d/2100)*a[:-d]
 return a
def make(prefix):
 items=[[],[],[]]
 for f in glob.glob('clips/*.npy'):
  if f.startswith('clips/'+prefix+'-'):items[int(f.split('-')[-2])].append(np.load(f))
 if not all(items):return
 print(prefix,[len(i) for i in items],[[round(np.median([len(x) for x in i])/16000,2)] for i in items],flush=True)
 samples=[];labels=[]
 for k in range(46):
  X=[]
  for j in range(64):
   y=random.choice([0,0,0,0,1,1,2,2])
   x=sample(random.choice(items[y]),y)
   if not y and r.random()<.2:x=sample(random.choice(items[0]),0)+r.uniform(0,.5)*x
   if not y and r.random()<.1:x*=0
   X.append(x);labels.append(y)
  X=np.array(X)
  noise=r.standard_normal(X.shape,dtype='f')
  noise+=np.cumsum(r.standard_normal(X.shape,dtype='f'),axis=1)*r.uniform(0,.045,(64,1))
  X+=noise*10**r.uniform(-3.7,-1.45,(64,1))
  samples.append(feat(X))
 np.savez('set_'+prefix+'.npz',p=np.array(samples).reshape(-1,64,32).astype('f'),y=labels)
if __name__=='__main__':
 import sys
 for p in sys.argv[1:]:make(p)
