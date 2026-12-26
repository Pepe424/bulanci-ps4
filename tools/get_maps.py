"""Download the fan maps archived by Herní archiv (herniarchiv.cz) and verify them. usage: get_maps.py original/maps"""
import concurrent.futures as cf,hashlib,html,json,os,re,sys,time,urllib.request
out=sys.argv[1]; os.makedirs(out,exist_ok=True); B='https://herniarchiv.cz'
def get(u):
    for k in range(4):
        try: return urllib.request.urlopen(urllib.request.Request(u,headers={'User-Agent':'Mozilla/5.0'}),timeout=60).read()
        except Exception as e: err=e; time.sleep(3*(k+1))
    raise err
sm=get(B+'/sitemap.xml').decode()
urls=sorted(set(re.findall(r'<loc>(https://herniarchiv\.cz/projects/bulanci/maps/[0-9a-f]{8}-[^<]*)</loc>',sm)))
lst=get(B+'/projects/bulanci/maps/').decode()
print(len(urls),'maps in sitemap;',len(set(re.findall(r'maps/([0-9a-f]{8})-',lst))),'on list page',flush=True)
def one(u):
    i=re.search(r'maps/([0-9a-f]{8})',u)[1]; p=f'{out}/{i}.eap'
    s=get(u).decode(); m={'id':i,'url':u,'files':sorted(set(re.findall(r'maps/files/([^"]+)',s)))}
    b=re.sub(r'<(script|style)\b.*?</\1>','',s,flags=re.S); t=[x.strip() for x in html.unescape(re.sub(r'<[^>]+>','\n',b)).split('\n') if x.strip()]
    for k,l in (('Autor','author'),('Rok','year'),('Soubor','file'),('SHA-256','sha256'),('GUID','guid')): m[l]=next((t[j+1] for j in range(len(t)-1) if t[j]==k),None)
    if not os.path.exists(p):
        d=get(f'{B}/projects/bulanci/maps/files/{i}.eap'); open(p+'.part','wb').write(d); os.rename(p+'.part',p); time.sleep(.2)
    d=open(p,'rb').read(); m['size']=len(d); m['ok']=hashlib.sha256(d).hexdigest()==m['sha256']
    return m
res=[];bad=[]
with cf.ThreadPoolExecutor(3) as ex:
    fs={ex.submit(one,u):u for u in urls}
    for n,f in enumerate(cf.as_completed(fs),1):
        try: res.append(f.result())
        except Exception as e: bad.append((fs[f],str(e)))
        if n%50==0: print(n,sum(r['size'] for r in res)//2**20,'MB',len(bad),'errors',flush=True)
json.dump(sorted(res,key=lambda r:r['id']),open(out+'/maps.json','w'),ensure_ascii=False,indent=1)
wrong=[r['id'] for r in res if not r['ok']]
print('done',len(res),'files',sum(r['size'] for r in res),'bytes; checksum mismatch',wrong,'errors',bad)
if bad or wrong or not res: os.remove(out+'/maps.json'); sys.exit(1)
