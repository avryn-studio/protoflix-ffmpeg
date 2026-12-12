"""Whole-film check: every packet there, no hole, and picture and sound still on the source's clock at 7 points.
python3 controle.py <run dir> <film>...  (numpy not needed)"""
import array,json,os,subprocess,sys
E=os.path.expanduser('~/pfdev/entiers'); FF=E+'/ffmpeg/bin/ffmpeg'; FP=E+'/ffmpeg/bin/ffprobe'; ENV=dict(os.environ,LD_LIBRARY_PATH=E+'/ffmpeg/lib')
def out(*a): return subprocess.run(a,capture_output=True,env=ENV)
def pk(f,s):
    r=out(FP,'-v','error','-select_streams',s,'-show_entries','packet=pts_time,duration_time','-of','csv=p=0',f).stdout.decode().split()
    return sorted((float(x.split(',')[0]),float(x.split(',')[1] or 0) if x.split(',')[1] not in('','N/A') else 0) for x in r if x and x[0]!='N')
def holes(p): return [(round(a[0],3),round(b[0]-a[0]-a[1],3)) for a,b in zip(p,p[1:]) if abs(b[0]-a[0]-a[1])>0.06]
def thumb(f,t,n,filt): 
    d=out(FF,'-nostdin','-v','error','-ss',f'{t:.3f}','-i',f,'-map','0:v:0','-frames:v',str(n),'-vf',filt+'scale=64:36:flags=area,format=gray','-f','rawvideo','-').stdout
    return [d[i:i+2304] for i in range(0,len(d)-2303,2304)]
def norm(b):
    m=sum(b)/len(b); v=[x-m for x in b]; s=sum(x*x for x in v)**.5 or 1; return [x/s for x in v]
def env(f,t,d):
    a=array.array('h',out(FF,'-nostdin','-v','error','-ss',f'{t:.3f}','-i',f,'-map','0:a:0','-t',str(d),'-ac','1','-ar','8000','-f','s16le','-').stdout)
    return [sum(abs(x) for x in a[i:i+40]) for i in range(0,len(a)-39,40)]  # 5 ms steps
R=sys.argv[1]
for w in sys.argv[2:]:
    d=f'{R}/{w}'; src=os.path.expanduser(f'~/pfdev/films-entiers/{w}-entier.mkv'); ini=sorted(f for f in os.listdir(d) if f.endswith('.init')); seg=sorted(f for f in os.listdir(d) if f.endswith('.seg'))
    tot=f'{d}/film.mp4'
    with open(tot,'wb') as o:
        for f in ini[:1]+seg: 
            with open(f'{d}/{f}','rb') as i: o.write(i.read())
    v,a,sv,sa=pk(tot,'v:0'),pk(tot,'a:0'),pk(src,'v:0'),pk(src,'a:0')
    r=dict(film=w,inits=len(ini),segments=len(seg),Go=round(os.path.getsize(tot)/1e9,2),images=len(v),images_source=len(sv),video=[v[0][0],round(sum(v[-1]),3)],source_video=[sv[0][0],round(sum(sv[-1]),3)],son=[a[0][0],round(sum(a[-1]),3)],source_son=[sa[0][0],round(sum(sa[-1]),3)],trous_video=holes(v)[:10],trous_video_source=holes(sv)[:10],trous_son=holes(a)[:10],trous_son_source=holes(sa)[:10])
    L=v[-1][0]; pts=[]
    for q in (.01,.15,.3,.5,.7,.85,.97):
        t=L*q; o=thumb(tot,t,1,''); s=thumb(src,t-.5,25,''); 
        if not o or len(s)<25: pts.append([round(t),'?']); continue
        n=norm(o[0]); c=[sum(x*y for x,y in zip(n,norm(b))) for b in s]; k=max(range(25),key=c.__getitem__)
        A,Bq=env(tot,t,8),env(src,t,8); m=min(len(A),len(Bq)); best=None
        if m>400:
            A,Bq=norm(A[:m]),norm(Bq[:m]); best=max(range(-100,101),key=lambda g:sum(A[i]*Bq[i+g] for i in range(max(0,-g),min(m,m-g))))*5
        pts.append(dict(t_s=round(t),image_ecart=k-12,ressemblance=round(c[k],4),image_en_place=round(c[12],4),son_ecart_ms=best))
    r['points']=pts
    x=out(FF,'-nostdin','-v','error','-threads','4','-hwaccel','cuda','-i',tot,'-f','null','-'); r['decodage']={'rc':x.returncode,'erreurs':x.stderr.decode()[:400]}
    print(json.dumps(r,ensure_ascii=False),flush=True); os.remove(tot)
