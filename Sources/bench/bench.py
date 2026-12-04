# 색인 시간(스레드별), 증분 색인, 검색 응답 시간 측정. macOS의 /usr/bin/time -l 사용
# 사용: python3 bench.py <hanseek 실행 파일> <문서 폴더> <결과.json>
import subprocess,time,re,os,statistics,random,json,shutil,sys,tempfile
H=sys.argv[1]; C=os.path.abspath(sys.argv[2]); OUT=sys.argv[3]
DB=os.path.join(tempfile.gettempdir(),'hanseek_bench.idx')
def run(args,env=None):
    t=time.perf_counter(); r=subprocess.run(['/usr/bin/time','-l',H]+args,capture_output=True,text=True); w=time.perf_counter()-t
    rss=int(re.search(r'(\d+)\s+maximum resident',r.stderr).group(1))/2**20
    return w,rss,r.stdout
res={}
for th in [1,2,4,6]:
    ws=[]
    for rep in range(2):
        w,rss,out=run(['index',C,'--full','--threads',str(th),'--db',DB]); ws.append(w)
    res[f'index_t{th}']=(min(ws),rss); print('threads',th,'%.2fs'%min(ws),'rss %.0fMB'%rss,out.splitlines()[0],flush=True)
res['idx_mb']=os.path.getsize(DB)/2**20; print('idx size %.1fMB'%res['idx_mb'])
w,rss,out=run(['index','--db',DB]); print('nochange %.3fs'%w,out.splitlines()[0]); res['nochange']=w
files=sorted(subprocess.run(['find',C,'-name','*.hwpx'],capture_output=True,text=True).stdout.strip().split('\n'))
random.seed(1); pick=random.sample(files,10)
tmp=tempfile.mkdtemp()  # 수정 전 원본 보관
for f in pick: shutil.copy(f,tmp)
import zipfile
for f in pick:
    z=zipfile.ZipFile(f); items={n:z.read(n) for n in z.namelist()}; z.close()
    s=items['Contents/section0.xml'].decode(); s=s.replace('</hs:sec>','<hp:p><hp:run><hp:t>증분 색인 확인용 문단</hp:t></hp:run></hp:p></hs:sec>'); items['Contents/section0.xml']=s.encode()
    with zipfile.ZipFile(f,'w',zipfile.ZIP_DEFLATED) as o:
        for n,d in items.items(): o.writestr(n,d)
w,rss,out=run(['index','--db',DB]); print('changed10 %.3fs rss %.0f'%(w,rss),out.splitlines()[0]); res['changed10']=(w,rss)
w,rss,out=run(['search','"증분 색인 확인용"','--db',DB]); print(out.splitlines()[1])
for f in pick: shutil.copy(os.path.join(tmp,os.path.basename(f)),f)
w,rss,out=run(['index','--db',DB]); print('restore',out.splitlines()[0])
Q=['대한민국','서울특별시','축구 선수','"제2차 세계 대전"','조선 왕조','물리학','컴퓨터 프로그래밍 언어','미국 -영국','강','수학 정리 증명','유럽 연합','태양계 행성','인공지능','한국 전쟁','올림픽 금메달','바이러스','민주주의','"대한민국의 국보"','고려','python']
rows=[]
for q in Q:
    walls=[];inner=[]
    for rep in range(7):
        w,rss,out=run(['search']+([q] if q.startswith('"') else q.split())+['--db',DB])
        walls.append(w); m=re.search(r'결과: 문서 (\d+)개 \(([\d.]+) ms\)',out); inner.append(float(m.group(2)))
    rows.append((q,int(m.group(1)),statistics.median(walls)*1000,statistics.median(inner),rss))
    print('%-22s docs=%5d wall=%.1fms search=%.2fms rss=%.0fMB'%rows[-1],flush=True)
res['queries']=rows
json.dump(res,open(OUT,'w'),ensure_ascii=False,indent=1)
