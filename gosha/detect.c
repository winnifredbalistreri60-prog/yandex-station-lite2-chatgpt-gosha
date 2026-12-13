#include <stdio.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <time.h>
#include <signal.h>
#include <fcntl.h>
#define BASE "/data/opt/alisa-standalone/"
#define SOCK "/tmp/alisa-standalone/gosha.sock"
static float weights[50000],x[8200],y[8200],spec[64][32],win[512],cs[256],sn[256],mel[257][32];
static short samples[512];
static void init(void){
 for(int i=0;i<512;i++)win[i]=.5-.5*cos(2*M_PI*i/511);
 for(int i=0;i<256;i++){cs[i]=cos(2*M_PI*i/512);sn[i]=-sin(2*M_PI*i/512);}
 double b[34];for(int i=0;i<34;i++)b[i]=780*pow(8200./780,i/33.)-700;
 for(int k=0;k<257;k++)for(int j=0;j<32;j++){
 double f=k*31.25;mel[k][j]=fmax(0,fmin((f-b[j])/(b[j+1]-b[j]),(b[j+2]-f)/(b[j+2]-b[j+1])));}
}
static void frame(void){
 float a[512],b[512]={0};
 for(int i=0,j=0;i<512;i++){
  a[j]=samples[i]*win[i]/32768;
  int k=256;while(k&&(j&k)){j^=k;k>>=1;} j|=k;
 }
 for(int n=1;n<512;n*=2)for(int h=0;h<512;h+=2*n)for(int j=h;j<h+n;j++){
  int k=(j-h)*256/n;float r=cs[k]*a[j+n]-sn[k]*b[j+n],v=sn[k]*a[j+n]+cs[k]*b[j+n];
  a[j+n]=a[j]-r;b[j+n]=b[j]-v;a[j]+=r;b[j]+=v;
 }
 memmove(spec,spec[1],63*sizeof(spec[0]));memset(spec[63],0,sizeof(spec[0]));
 for(int k=0;k<257;k++){
  float p=a[k]*a[k]+b[k]*b[k];for(int j=0;j<32;j++)spec[63][j]+=p*mel[k][j];
 }
}
static int predict(float *conf){
 float peak=0,u=0,s=0;
 for(int i=0;i<2048;i++)if(spec[i/32][i%32]>peak)peak=spec[i/32][i%32];
 *conf=0;if(peak<.025)return 0;
 for(int i=0;i<2048;i++){float z=logf(fmaxf(spec[i/32][i%32],peak*1e-7f+1e-14f));x[i]=z;u+=z;s+=z*z;}
 u/=2048;s=1/(sqrtf(fmaxf(0,s/2048-u*u))+.2f);
 for(int i=0;i<2048;i++)x[i]=(x[i]-u)*s;
 int ch[]={1,12,20,32,48},H=64,W=32;
 float *p=weights;
 for(int l=0;l<4;l++){
  int c=ch[l],o=ch[l+1];float *bias=p+9*c*o;int at=0;
  for(int h=0;h<H;h+=2)for(int w=0;w<W;w+=2)for(int d=0;d<o;d++){
   float z=bias[d];const float *k=p+d*9*c;
   for(int j=h-1;j<=h+1;j++,k+=3*c)if(j>=0){
    int skip=w?0:c;const float *src=x+(j*W+(w?w-1:0))*c;
    for(int q=skip;q<3*c;q++)z+=src[q-skip]*k[q];
   }
   y[at++]=z>0?z:0;
  }
  memcpy(x,y,at*sizeof(float));p=bias+o;H/=2;W/=2;
 }
 float scores[3];int best=0;
 for(int i=0;i<3;i++){float z=p[3*384+i];for(int j=0;j<384;j++)z+=x[j]*p[384*i+j];scores[i]=z;if(z>scores[best])best=i;}
 float sum=0;for(int i=0;i<3;i++)sum+=expf(scores[i]-scores[best]);*conf=1/sum;return best;
}
static int unmuted(void){
 FILE *f=fopen("/sys/kernel/debug/gpio","r");if(!f)return 0;
 char line[256];int ok=0;
 while(fgets(line,sizeof(line),f))if(strstr(line,"|mute-switch ")&&strstr(line," hi")){ok=1;break;}
 fclose(f);return ok;
}
static int active(void){return access("/tmp/alisa-standalone/microphone.sock",F_OK)==0;}
static void write_str(const char *path,const char *val){
 FILE *f=fopen(path,"w");
 if(f){fputs(val,f);fclose(f);}
}
static void flash_green(void){
 if(!unmuted())return;
 const char *cols[]={"red","green","blue"};
 char p[80];
 for(int r=1;r<=3;r++)for(int c=0;c<3;c++){
  snprintf(p,sizeof(p),"/sys/class/leds/plum:%s:ring%d/trigger",cols[c],r);
  write_str(p,"none\n");
 }
 for(int r=1;r<=3;r++)for(int c=0;c<3;c++){
  snprintf(p,sizeof(p),"/sys/class/leds/plum:%s:ring%d/brightness",cols[c],r);
  write_str(p,c==1?"180\n":"0\n");
 }
 struct timespec ts={0,450000000L};
 nanosleep(&ts,NULL);
 if(!active()){
  for(int r=1;r<=3;r++)for(int c=0;c<3;c++){
   snprintf(p,sizeof(p),"/sys/class/leds/plum:%s:ring%d/brightness",cols[c],r);
   write_str(p,"0\n");
   snprintf(p,sizeof(p),"/sys/class/leds/plum:%s:ring%d/trigger",cols[c],r);
   write_str(p,"led_ring_fb\n");
  }
 }
}
static void spawn_action(int code){
 pid_t pid=fork();
 if(pid==0){
  int nullfd=open("/dev/null",O_RDWR);
  if(nullfd>=0){
   dup2(nullfd,0);dup2(nullfd,1);dup2(nullfd,2);
   if(nullfd>2)close(nullfd);
  }
  execl(BASE "bin/alisa-standalone","alisa-standalone",code==1?"open":"close",BASE "state",(char*)NULL);
  _exit(127);
 }
}
static int votes[3],pos,ticks,quiet;
static void reset(void){
 memset(samples,0,sizeof(samples));memset(spec,0,sizeof(spec));memset(votes,0,sizeof(votes));pos=0;ticks=0;
}
static void accept_audio(short *pcm,int n,int test){
 for(int i=0;i<n;i++){
  samples[192+pos++]=pcm[i];
  if(pos<320)continue;
  pos=0;frame();memmove(samples,samples+320,192*sizeof(short));
  ticks++;if(quiet){quiet--;continue;}
  int stride20=(test==2)||(!test&&active());
  if(ticks<15||(!stride20&&(ticks%2)))continue;
  float conf;int code=predict(&conf);
  if(test&&code)printf("%d %d %.5f\n",ticks,code,conf);
  if(!test&&code&&conf>.75f){printf("see code=%d conf=%d votes=%d,%d\n",code,(int)(conf*10000),votes[1],votes[2]);fflush(stdout);}
  votes[1]=(code==1&&conf>=.84f)?votes[1]+1:0;
  votes[2]=(code==2&&conf>=.85f)?votes[2]+1:0;
  if(test||!code||votes[code]<2)continue;
  if(!unmuted()||((code==1)==active()))continue;
  if(access("/tmp/alisa-standalone/gosha-enabled",F_OK)==0){
   if(code==1){
    int mk=open("/tmp/alisa-standalone/gosha-opening",O_WRONLY|O_CREAT|O_TRUNC,0600);
    if(mk>=0)close(mk);
   }else{
    unlink("/tmp/alisa-standalone/gosha-opening");
   }
   spawn_action(code);
   if(code==1)flash_green();
   printf("action=%d conf=%d\n",code,(int)(conf*10000));fflush(stdout);
  }else {printf("shadow=%d conf=%d\n",code,(int)(conf*10000));fflush(stdout);}
  reset();quiet=130;
 }
}
int main(int argc,char **argv){
 umask(077);signal(SIGCHLD,SIG_IGN);init();FILE *f=fopen("weights.bin","rb");
 if(!f||fread(weights,sizeof(float),50000,f)!=23119)return 2;
 fclose(f);
 short pcm[160];
 if(argc>1&&(!strcmp(argv[1],"test")||!strcmp(argv[1],"test20"))){
  int tmode=!strcmp(argv[1],"test20")?2:1;
  int n;while((n=fread(pcm,2,160,stdin)))accept_audio(pcm,n,tmode);
  return 0;
 }
 int fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC,0);
 struct sockaddr_un ad={.sun_family=AF_UNIX,.sun_path=SOCK};
 if(fd<0||bind(fd,(void*)&ad,sizeof(ad)))return 3;
 int allowed=0,k=0;struct timespec t,last={0};unsigned count=0;
 for(;;){
  int len=recv(fd,pcm,sizeof(pcm),0);
  if(len<0)continue;
  if(len==0)continue;
  clock_gettime(CLOCK_MONOTONIC,&t);
  if((t.tv_sec-last.tv_sec)+(t.tv_nsec-last.tv_nsec)*1e-9>.22){reset();k=0;}
  last=t;
  if(k++%6==0)allowed=unmuted();
  if(!allowed){reset();continue;}
  if(++count==100) {puts("audio ready");fflush(stdout);}
  accept_audio(pcm,len/2,0);
 }
 return 1;
}
