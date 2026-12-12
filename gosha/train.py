from features import *
import torch as t,torch.nn as nn,glob,time,sys
t.set_num_threads(6);t.manual_seed(7)
d=[];y=[];v=[]
for f in sorted(glob.glob('set_*.npz')):
 a=np.load(f); d.append(a['p']);y.append(a['y']);v+=[f[4:-4]]*len(y[-1])
X=t.from_numpy(np.concatenate(d));Y=t.from_numpy(np.concatenate(y));del d
test=t.as_tensor(np.array(v)=='ruslan')
train=t.where(~test)[0];print(len(train),test.sum(),flush=True)
layers=[]
for i,o in [(1,12),(12,20),(20,32),(32,48)]:
 layers.extend([nn.Conv2d(i,o,3,2,1,bias=False),nn.BatchNorm2d(o),nn.ReLU()])
model=nn.Sequential(*layers,nn.Flatten(),nn.Dropout(.35),nn.Linear(384,3)).to(memory_format=t.channels_last)
opt=t.optim.AdamW(model.parameters(),lr=.002)
def prep(x,aug):
 n=len(x)
 if aug:
  x=x*t.exp(t.nn.functional.interpolate(t.randn(n,1,6)*1.1,32,mode='linear'))
  x=x*t.exp(t.randn(n,1,32)*.3)
 z=t.log(t.maximum(x,x.amax((1,2),True)*1e-7+1e-14))
 z=(z-z.mean((1,2),True))/(z.std((1,2),keepdim=True,unbiased=False)+.2)
 if aug:
  z+=t.randn_like(z)*.13
  z.masked_fill_((t.arange(32)-t.randint(-32,33,(n,1))).abs()[:,None,:]<2,0)
  z.masked_fill_((t.arange(64)-t.randint(-64,65,(n,1))).abs()[:,:,None]<2,0)
 return z[:,None]
def export():
 with open('weights.bin','wb') as f:
  for i in range(0,12,3):
   c=t.nn.utils.fusion.fuse_conv_bn_eval(model[i],model[i+1])
   c.weight.detach().permute(0,2,3,1).contiguous().numpy().tofile(f);c.bias.detach().numpy().tofile(f)
  model[-1].weight.detach().reshape(3,48,4,2).permute(0,2,3,1).contiguous().numpy().tofile(f);model[-1].bias.detach().numpy().tofile(f)
for epoch in range(21):
 if epoch==14:train=t.arange(len(Y))
 if epoch in [10,17]:opt.param_groups[0]['lr']*=.45
 model.train()
 for idx in train[t.randperm(len(train))].split(128):
  out=model(prep(X[idx],True))
  loss=nn.functional.cross_entropy(out,Y[idx])
  opt.zero_grad();loss.backward();opt.step()
 model.eval()
 with t.no_grad():
  p=t.cat([model(prep(b,False)).softmax(1) for b in X[test].split(256)])
  print(epoch,'correct %.3f'%((p.argmax(1)==Y[test]).float().mean()),'false opens',((p[:,1]>.99)&(Y[test]==0)).sum().item(),'recall',*[round(float((p[Y[test]==i,i]>.99).float().mean()),3) for i in (1,2)],flush=True)
  export()
