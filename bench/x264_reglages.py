"""Réglages de x264 notés face au réglage du serveur : VMAF (moyenne / 5 % pires), SSIM, CAMBI, débit.

  FF=<notre ffmpeg> [TAG=720] python3 x264_reglages.py LISTE
  LISTE : une ligne par réglage, nom|preset|crf|x264-params|fils ; la première s'appelle « ref ».

8 scènes de 10 s, préparées comme le serveur et gardées sans perte. TAG=720 : 720p à 2 Mb/s.
Dossiers : W, FILMS et VM (un FFmpeg avec libvmaf), ci-dessous.
"""
import os,subprocess,sys,json
W=os.path.expanduser('~/pf-hp-q'); FILMS=os.path.expanduser('~/pfdev/films')
FF=os.environ.get('FF'); VM=os.path.expanduser('~/pfdev/ffvmaf'); VM=VM if os.path.isfile(VM) else VM+'/bin/ffmpeg'
KF="expr:gte(t,if(lt(n_forced,2),n_forced,2*(n_forced-1)))"
FILM={'heart':('heart-4k-sdr',0,8000000,800,0),'forrest':('forrest-4k-hdr10',1,3497023,802,1000),'inter':('interstellar-4k-hdr10',1,5428870,1080,1242),'odydv':('odyssee-4k-dv8-imax',1,6385388,1080,97)}
SC=[('heart',10),('heart',50),('heart',90),('forrest',10),('forrest',50),('inter',10),('inter',50),('odydv',50)]
def run(c):
    r=subprocess.run(['nice','-n','19']+c,capture_output=True,text=True,stdin=subprocess.DEVNULL)
    if r.returncode: print(' '.join(c),r.stderr[-1500:]); sys.exit(1)
    return r
TAG=os.environ.get('TAG','')
if TAG=='720': FILM={k:(v[0],v[1],2000000,{800:534,802:534,1080:720}[v[3]],v[4]) for k,v in FILM.items()}
WD=1280 if TAG=='720' else 1920
def ref(f,s): return f'{W}/ref/{f}-{s}{TAG if TAG=="720" else ""}.mkv'
def prep():
    for f,s in SC:
        n,h,cap,H,pk=FILM[f]
        if os.path.exists(ref(f,s)): continue
        run([FF,'-nostdin','-v','error','-threads','4','-ss',str(s),'-t','10','-i',f'{FILMS}/{n}.mkv','-map','0:v:0','-vf',f'zscale=w={WD}:h={H}:f=bicubic'+(f',tonemap_protoflix=peak={pk}:dynamic=1' if h else '')+',format=yuv420p','-c:v','libx264','-preset','ultrafast','-qp','0','-threads','6','-y',ref(f,s)])
def q(name,preset,crf,params,thr):
    out=[]
    for f,s in SC:
        cap=FILM[f][2]; o=f'{W}/enc-{os.getpid()}.mkv'; c=f'{W}/v-{os.getpid()}.csv'
        run([FF,'-nostdin','-v','error','-i',ref(f,s),'-c:v','libx264','-preset',preset,'-profile:v','high','-level:v','4.1','-crf',crf,'-maxrate',str(cap),'-bufsize',str(2*cap),'-threads',thr,'-force_key_frames',KF,'-x264-params','log-level=error:'+params,'-y',o])
        run([VM,'-nostdin','-v','error','-i',o,'-i',ref(f,s),'-lavfi',f'[0:v]setpts=N/TB[d];[1:v]setpts=N/TB[r];[d][r]libvmaf=model=version=vmaf_v0.6.1:feature=name=float_ssim|name=cambi:n_threads=5:log_fmt=csv:log_path={c}','-f','null','-'])
        L=[l.strip().split(',') for l in open(c)]; i=L[0].index('vmaf'); j=L[0].index('float_ssim'); k=L[0].index('cambi')
        v=sorted(float(l[i]) for l in L[1:]); m=sum(v)/len(v); n=max(1,len(v)//20)
        out.append((m,sum(v[:n])/n,sum(float(l[j]) for l in L[1:])/len(v),os.path.getsize(o)*8/1e4,sum(float(l[k]) for l in L[1:])/len(v)))
    json.dump(out,open(f'{W}/r-{TAG}{name}.json','w')); b=f'{W}/r-{TAG}ref.json'; b=json.load(open(b))
    print(f'{name:14s}',' '.join(f'{a[0]-x[0]:+.2f}/{a[1]-x[1]:+.2f}' for a,x in zip(out,b)),'| moy %+.2f/%+.2f ssim %+.5f débit %+.1f%% cambi %.3f (ref %.3f)'%(sum(a[0]-x[0] for a,x in zip(out,b))/len(b),sum(a[1]-x[1] for a,x in zip(out,b))/len(b),sum(a[2]-x[2] for a,x in zip(out,b))/len(b),100*(sum(a[3] for a in out)/sum(x[3] for x in b)-1),sum(a[4] for a in out)/len(b),sum(x[4] for x in b)/len(b)),flush=True)
if __name__=='__main__':
    os.makedirs(W+'/ref',exist_ok=True); prep()
    print(' '*14,' '.join(f'{f}{s}' for f,s in SC))
    for l in open(sys.argv[1]):
        l=l.strip()
        if l: q(*l.split('|'))
