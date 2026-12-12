"""Whole films on the laptop, as real players: each viewer plays its film at 1x from start to end, keeps 30 s fetched,
reports its position, and stores every segment for the checks after. Samples the machine every 10 s.
python3 entiers.py <out dir> <films> ; base 127.0.0.1:18197, account and token in ./compte.json"""
import datetime,json,os,subprocess,sys,threading,time,urllib.parse,urllib.request,secrets
OUT,FILMS=sys.argv[1],sys.argv[2].split(','); HEVC=os.environ.get('PF_HEVC','1')=='1'
BASE='http://127.0.0.1:18197'; HERE=os.path.dirname(os.path.abspath(__file__)); os.makedirs(OUT,exist_ok=True); TOK=None
def req(m,u,b=None,raw=False,tok=None):
    u=u if u.startswith('http') else BASE+u; h={'Content-Type':'application/json','Origin':BASE}
    if tok or TOK: h['Authorization']='Bearer '+(tok or TOK)
    with urllib.request.urlopen(urllib.request.Request(u,method=m,headers=h,data=None if b is None else json.dumps(b).encode()),timeout=180) as x: d=x.read()
    return d if raw else (json.loads(d) if d else None)
cf=HERE+'/compte.json'
if os.path.exists(cf): TOK=json.load(open(cf))['token']
else:
    code=open(HERE+'/data/setup-code').read().strip()
    r=req('POST','/api/v1/setup',{'email':'banc@example.test','password':secrets.token_hex(16),'display_name':'Banc','device':{'name':'Banc','client':'banc'},'session_mode':'token','setup_token':code})
    TOK=r['token']; fd=os.open(cf,os.O_WRONLY|os.O_CREAT,0o600); os.write(fd,json.dumps({'token':TOK}).encode()); os.close(fd)
    req('POST','/api/v1/libraries',{'name':'Entiers','kind':'movies','paths':[os.path.expanduser('~/pfdev/films-entiers')]}); time.sleep(60)
# One account per film: the server keeps two conversions per account at most.
tf=HERE+'/comptes.json'; TOKS=json.load(open(tf)) if os.path.exists(tf) else []
while len(TOKS)<len(FILMS):
    n=len(TOKS)+1; inv=req('POST','/api/v1/invitations',{'role':'adult','note':f'banc {n}'})
    TOKS.append(req('POST',f"/api/v1/invitations/by-code/{inv['code']}/accept",{'email':f'banc{n}@example.test','password':secrets.token_urlsafe(18),'display_name':f'Banc {n}','locale':'fr','device':{'name':f'banc-{n}','client':'banc'},'session_mode':'token'})['token'])
fd=os.open(tf,os.O_WRONLY|os.O_CREAT|os.O_TRUNC,0o600); os.write(fd,json.dumps(TOKS).encode()); os.close(fd)
by={}
for i in req('GET','/api/v1/items?limit=50')['items']:
    for w in FILMS:
        if w in (i.get('title') or '').lower(): by[w]=i['id']
log=open(OUT+'/journal.txt','a')
def say(*a): print(datetime.datetime.now().strftime('%H:%M:%S'),*a,file=log,flush=True)
say('films',by)
def now(): return datetime.datetime.now(datetime.timezone.utc).isoformat()
def play(w,res):
    tk=TOKS[FILMS.index(w)]
    def req(m,u,b=None,raw=False): return globals()['req'](m,u,b,raw,tk)
    r=res[w]={'attentes':[],'ecart_horloge_s':0}; d=f'{OUT}/{w}'; os.makedirs(d,exist_ok=True)
    try:
        v=[{'codec':'h264','max_width':1920,'max_height':1080,'bit_depths':[8]}]+([{'codec':'hevc','max_width':1920,'max_height':1080,'bit_depths':[8,10]}] if HEVC else [])
        t0=time.time(); s=req('POST','/api/v1/playback/sessions',{'item_id':by[w],'quality':'1080p','capabilities':{'profile':'web-chromium@1','video':v}})
        r['sortie']=s['output']; r['mode']=s['mode']; url=s['delivery']['url']; sid=s['id']; r['avance_s']=[]
        n=0; ends=[]; pos=0.0; on=False; seq=0; rep=0; stall=None; inits=set(); last=time.time(); octets=0; done=False; order=open(d+'/ordre.txt','w'); r['segments_absents']=0
        while True:
            t=time.time(); dt=t-last; last=t
            if on:
                a=ends[-1] if ends else 0
                if pos+dt<=a:
                    pos+=dt
                    if stall: r['attentes'].append([round(pos),round(t-stall,1)]); say(w,'reprise à',round(pos),'s après',round(t-stall,1),'s'); stall=None
                else:
                    pos=a
                    if done: break
                    if not stall: stall=t-(dt-max(a-pos,0)); say(w,'ATTENTE à',round(pos))
            pl=req('GET',url,raw=True).decode()
            if '#EXT-X-STREAM-INF' in pl: url=urllib.parse.urljoin(url,[l for l in pl.splitlines() if l and l[0]!='#'][0]); continue
            segs=[]; T=0; x=0; init=None
            for l in pl.splitlines():
                if l.startswith('#EXT-X-MAP:URI='): init=l.split('"')[1]
                elif l.startswith('#EXTINF:'): x=float(l[8:].split(',')[0])
                elif l and l[0]!='#': T+=x; segs.append((l,T,init))
            r['parties']=pl.count('#EXT-X-DISCONTINUITY')+1
            if t-rep>=5: r['avance_s'].append(round(T-pos))
            while n<len(segs) and (not ends or ends[-1]<pos+30):
                name,e,init=segs[n]
                for k in ([init] if init and init not in inits else []):
                    open(f'{d}/{n:06d}.init','wb').write(req('GET',urllib.parse.urljoin(url,k),raw=True)); inits.add(k)
                b=req('GET',urllib.parse.urljoin(url,name),raw=True); octets+=len(b); open(f'{d}/{n:06d}.seg','wb').write(b); order.write(f'{n} {init} {name} {e:.3f}\n'); order.flush(); ends.append(e); n+=1
                if not on: on=True; last=time.time(); r['premier_segment_s']=round(last-t0,2)
            done='#EXT-X-ENDLIST' in pl and n==len(segs)
            if on and t-rep>=5:
                rep=t; seq+=1; req('PUT',f'/api/v1/playback/sessions/{sid}/progress',{'position_ms':int(pos*1000),'state':'buffering' if stall else 'playing','seq':seq,'client_event_at':now()})
            time.sleep(1)
        r.update(lu_s=round(pos,2),segments=n,Go=round(octets/1e9,2),duree_reelle_s=round(time.time()-t0)); say(w,'FIN',r['lu_s'])
        req('DELETE',f'/api/v1/playback/sessions/{sid}')
    except Exception as e:
        r['erreur']=repr(e)[:200]+(e.read()[:200].decode() if hasattr(e,'read') else ''); say(w,'ERREUR',r['erreur'])
    r['avance_s']={'min':min(r.get('avance_s')or[0]),'max':max(r.get('avance_s')or[0])}
res={}; stop=threading.Event()
def sample():
    m=open(OUT+'/machine.csv','a'); m.write('t;srv_Mo;ffmpeg_n;ffmpeg_Mo;ffmpeg_max_Mo;carte_Mo;carte_C;carte_W;cpu_C;charge;cache_Mo\n')
    srv=open(HERE+'/srv.pid').read().strip()
    while not stop.wait(10):
        try:
            def rss(p):
                for l in open(f'/proc/{p}/status'):
                    if l.startswith('VmRSS'): return int(l.split()[1])//1024
                return 0
            ps=subprocess.run(['pgrep','-f',HERE+'/ffmpeg/bin/ffmpeg'],capture_output=True,text=True).stdout.split(); F=[]
            for p in ps:
                try: F.append(rss(p))
                except OSError: pass
            g=subprocess.run(['nvidia-smi','--query-gpu=memory.used,temperature.gpu,power.draw','--format=csv,noheader,nounits'],capture_output=True,text=True).stdout.strip().split(', ')
            c=[int(open(f'/sys/class/hwmon/{h}/temp1_input').read())//1000 for h in os.listdir('/sys/class/hwmon') if open(f'/sys/class/hwmon/{h}/name').read().strip()=='k10temp'][0]
            du=subprocess.run(['du','-sm',HERE+'/data/cache/transcode'],capture_output=True,text=True).stdout.split()[0]
            m.write(';'.join(map(str,[int(time.time()),rss(srv),len(F),sum(F),max(F or [0]),*g,c,os.getloadavg()[0],du]))+'\n'); m.flush()
        except Exception as e: say('mesure',repr(e)[:100])
threading.Thread(target=sample,daemon=True).start()
ts=[threading.Thread(target=play,args=(w,res)) for w in FILMS]
for t in ts: t.start(); time.sleep(20)
for t in ts: t.join()
stop.set(); json.dump(res,open(OUT+'/resultat.json','w'),ensure_ascii=False,indent=1); say('TERMINE')
