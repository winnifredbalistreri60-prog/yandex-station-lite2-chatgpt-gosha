import numpy as np,glob,subprocess,collections
from concurrent.futures import ThreadPoolExecutor
def one(f):
 x=np.load(f);x=np.pad(x,(16800,16500));x=(x*2200+rng.normal(0,5,len(x))).astype('int16')
 rows=subprocess.check_output(['./testpc','test'],input=x.tobytes()).decode().splitlines()
 a={int(t):(int(i),float(p)) for t,i,p in map(str.split,rows)}
 g=[max([min(v,a.get(t+4,(0,0))[1]) for t,(i,v) in a.items() if i==cls and a.get(t+4,(0,0))[0]==cls] or [0]) for cls in (1,2)]
 return (f,*g)
rng=np.random.default_rng(42)
with ThreadPoolExecutor(5) as pool:r=list(pool.map(one,sorted(glob.glob('hold/*.npy'))))
for k in sorted({f.split('-')[0] for f,_,_ in r}):
 z=[(int(f.split('-')[1]),p,q) for f,p,q in r if f.startswith(k+'-')]
 print(k,[(sum((p>=.9985 if j==1 else q>=.995) for i,p,q in z if i==j),sum(i==j for i,p,q in z)) for j in [1,2]],'false alarms',sum(i==0 and p>=.9985 for i,p,q in z))
print('negative',[(f,round(p,3)) for f,p,q in r if '-0-' in f and p>=.9985][:12])
