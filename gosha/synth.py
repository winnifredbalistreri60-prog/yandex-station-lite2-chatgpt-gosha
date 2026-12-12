import os, numpy as np,ctypes as ct,sys,glob
neg='Алиса|Яндекс|Кошка|Миша|Саша|Маша|Даша|Гош|хорошо|Горка|гора|гости|гораздо|Галя|Жора|Гриша|кошка спит|сколько|что же|можно|громче|тише|послушай|как дела|пожалуйста|Глаша|груша|Горшок|тоже|боже|кожа|хочешь|хороший|как же|кто же|уже|нож|Гога|годы|уши|дождь|музыка|скажите|сейчас|ладно|привет|стоп|хватит|открой чат|Алёша|Антоша|голос|гость|крошка|голову|Гаврила|конечно|немножко|молодец|завтра|погода|знаешь|помоги|спасибо|очень|хорошая|расскажи|выключи|закрой чат|доброе утро|всё|хорош|слышишь|давай|сегодня|говоришь|хватает|больше|сможешь|бабушка|где же|попробуй|другой|можешь|на что|ты кто|привет как дела|просто|возьми|слушай|не хочу|хорошо спасибо|расскажи про погоду|и что дальше|что ты умеешь|как прошёл день|ну давай поговорим|пойдем гулять|достаточно|Господи|громкость|вообще|позже|вот что|можно потише|да|нет|тоже хватит|Саша хватит|кошка хватит|Алиса хватит'.split('|')
def save(v,j,y,x,sr):
 x=np.asarray(x,dtype='f');x/=max(1e-5,abs(x).max()); x=np.interp(np.arange(0,len(x),sr/16000),np.arange(len(x)),x)
 nz=np.where(abs(x)>.025)[0]
 if len(nz): np.save(f'clips/{v}-{y}-{j}.npy',x[max(0,nz[0]-400):nz[-1]+350].astype('f'))
if sys.argv[1]=='e':
 e=ct.CDLL('libespeak-ng.so.1');rate=e.espeak_Initialize(2,0,None,0);print(rate)
 cb=ct.CFUNCTYPE(ct.c_int,ct.POINTER(ct.c_short),ct.c_int,ct.c_void_p)
 @cb
 def read(p,n,ev):
  if n>0:chunks.append(np.ctypeslib.as_array(p,shape=(n,)).copy())
  return 0
 e.espeak_SetSynthCallback(read)
 for v in ['ru','ru+m2','ru+f2','ru+f4','ru+m5']:
  if e.espeak_SetVoiceByName(v.encode()):continue
  for i,t in enumerate(['Гоша']*6+['Гоша хватит']*6+neg):
   chunks=[];s=t.encode();e.espeak_SetParameter(1,140+13*(i%6),0);e.espeak_Synth(s,len(s)+1,0,1,0,1,None,None)
   save(v,i,1 if i<6 else 2 if i<12 else 0,np.concatenate(chunks),rate)
else:
 import onnxruntime as rt
 orig=rt.SessionOptions; opt=orig();opt.intra_op_num_threads=2;rt.SessionOptions=lambda:opt
 from piper import PiperVoice,SynthesisConfig
 v=sys.argv[1];m=PiperVoice.load(glob.glob('voices/*'+v+'*.onnx')[0])
 for i,t in enumerate(['Гоша','Гоша!','Гоша?','Го́ша']*7+['Гоша, хватит','Гоша хватит!']*12+neg):
  chunks=list(m.synthesize(t,syn_config=SynthesisConfig(length_scale=[.84,1.,1.14,.94][(i//3)%4],normalize_audio=False)))
  if chunks:save(v,i,1 if i<28 else 2 if i<52 else 0,np.concatenate([c.audio_float_array for c in chunks]),m.config.sample_rate)
