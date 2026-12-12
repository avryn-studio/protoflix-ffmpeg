"""Is the sound still on the source's clock? The 5 ms envelope of 8 s, at 7 points and 4 s after each join, against the source's."""
import array,os,subprocess
J=os.path.expanduser('~/pfdev/jf/usr/lib/jellyfin-ffmpeg'); ENV=dict(os.environ,LD_LIBRARY_PATH=J+'/lib')
def env(f,t,d):
    a=array.array('h',subprocess.run([J+'/ffmpeg','-nostdin','-v','error','-ss',f'{t:.3f}','-i',f,'-map','0:a:0','-t',str(d),'-ac','1','-ar','8000','-f','s16le','-'],capture_output=True,env=ENV).stdout)
    v=[sum(abs(x) for x in a[i:i+40]) for i in range(0,len(a)-39,40)]; m=sum(v)/max(len(v),1); v=[x-m for x in v]; s=sum(x*x for x in v)**.5 or 1; return [x/s for x in v]
for w in ('heart','forrest','interstellar'):
    d='rtx3/'+w; tot=d+'/film2.mp4'; fs=sorted(os.listdir(d))
    with open(tot,'wb') as o:
        for f in [f for f in fs if f.endswith('.init')][:1]+[f for f in fs if f.endswith('.seg')]: o.write(open(d+'/'+f,'rb').read())
    L=[l.split() for l in open(d+'/ordre.txt')]; end=float(L[-1][3]); joins=[float(a[3]) for a,b in zip(L,L[1:]) if a[1]!=b[1]]
    for t in [end*q for q in (.01,.15,.3,.5,.7,.85,.97)]+[j-4 for j in joins]:
        A,B=env(tot,t,8),env(os.path.expanduser(f'~/pfdev/films-entiers/{w}-entier.mkv'),t,8); m=min(len(A),len(B))
        c={g:sum(A[i]*B[i+g] for i in range(max(0,-g),min(m,m-g))) for g in range(-100,101)}; k=max(c,key=c.get)
        print(w,round(t),'ecart_ms',k*5,'ressemblance',round(c[k],3),flush=True)
    os.remove(tot)
