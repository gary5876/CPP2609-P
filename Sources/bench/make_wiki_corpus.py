# 위키백과 덤프의 일반 문서 앞 N건을 HWPX로 저장 (1만 개 성능 측정용)
# 사용: python3 make_wiki_corpus.py <덤프.bz2> <문서 수> <출력 폴더>
import bz2,re,sys,os,zipfile,html
dump=sys.argv[1]; N=int(sys.argv[2]); out=sys.argv[3]; os.makedirs(out,exist_ok=True)
tpl=os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','samples','학생회_정기_회의록.hwpx')  # 서식 원본
z=zipfile.ZipFile(tpl); names=z.namelist(); sec=z.read('Contents/section0.xml').decode()
# 첫 문단 서식을 재사용
m=re.search(r'<hp:p [^>]*>.*?</hp:p>',sec,re.S); head=sec[:m.start()]; tail=sec[sec.rfind('</hs:sec>'):]
para=m.group(0)
pm=re.search(r'(<hp:p [^>]*>)(.*?<hp:run [^>]*>)',para,re.S); popen=pm.group(1); ropen=re.search(r'<hp:run [^>]*>',para).group(0)
def clean(t):
    t=re.sub(r'<!--.*?-->','',t,flags=re.S); t=re.sub(r'<ref[^>]*/>|<ref.*?</ref>','',t,flags=re.S)
    for _ in range(3): t=re.sub(r'\{\{[^{}]*\}\}','',t)
    t=re.sub(r'\{\|.*?\|\}','',t,flags=re.S)
    t=re.sub(r'\[\[(?:파일|File|분류|Category|그림|Image):[^\]]*\]\]','',t)
    t=re.sub(r'\[\[(?:[^|\]]*\|)?([^\]]*)\]\]',r'\1',t)
    t=re.sub(r'\[https?://\S+ ([^\]]*)\]',r'\1',t); t=re.sub(r"'{2,}",'',t); t=re.sub(r'<[^>]+>','',t)
    t=html.unescape(t)
    ps=[]
    for l in t.split('\n'):
        l=l.strip().strip('=').strip()
        if not l or l.startswith(('|','!','{','}','__')): continue
        l=re.sub(r'^[*#:;]+\s*','',l)
        if len(l)>1: ps.append(l)
    return ps
def esc(s): return s.replace('&','&amp;').replace('<','&lt;').replace('>','&gt;')
n=0; total=0
with bz2.open(dump,'rt',encoding='utf8') as f:
    buf=[]; inpage=False
    for line in f:
        if '<page>' in line: inpage=True; buf=[]
        if inpage: buf.append(line)
        if '</page>' in line:
            inpage=False; p=''.join(buf)
            if '<ns>0</ns>' not in p or '<redirect' in p: continue
            title=html.unescape(re.search(r'<title>(.*?)</title>',p).group(1))
            tm=re.search(r'<text[^>]*>(.*?)</text>',p,re.S)
            if not tm: continue
            ps=clean(html.unescape(tm.group(1)))
            body=sum(len(x) for x in ps)
            if body<800: continue  # 짧은 문서 제외
            ps=[title]+ps
            x=head+''.join(f'{popen}{ropen}<hp:t>{esc(s)}</hp:t></hp:run></hp:p>' for s in ps)+tail
            safe=re.sub(r'[\\/:*?"<>|]','_',title)[:80]
            d=os.path.join(out,'%02d'%(n//500)); os.makedirs(d,exist_ok=True)
            with zipfile.ZipFile(os.path.join(d,f'{n:05d}_{safe}.hwpx'),'w') as o:
                for nm in names:
                    data=x.encode() if nm=='Contents/section0.xml' else z.read(nm)
                    o.writestr(nm,data,compress_type=zipfile.ZIP_STORED if nm=='mimetype' else zipfile.ZIP_DEFLATED)
            n+=1; total+=body
            if n>=N: break
print(n,'docs, chars',total)
