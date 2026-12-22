"""Damaged inputs must produce a clean error, never a crash (binary is built with ASan/UBSan)."""
import sys,random,subprocess,os
from concurrent.futures import ThreadPoolExecutor
exe,vrm,fx,w=sys.argv[1:5]; bone=fx+'/chara_common/bone.par'; mesh=fx+'/chara/w64/adv/c_cm_kiryu/mesh.par'
def run(i):
    r=random.Random(i); which=(vrm,bone,mesh)[i%3]; d=bytearray(open(which,'rb').read())
    if i%7==0: d=d[:r.randrange(len(d))]
    else:
        for _ in range(r.choice([1,4,30])): d[r.randrange(min(len(d),r.choice([200,8000,len(d)])))]=r.randrange(256)
    o=f'{w}/f{i}'; os.makedirs(o,exist_ok=True); p=o+'/in'; open(p,'wb').write(d); a=[p if x==which else x for x in (vrm,bone,mesh)]
    c=subprocess.run([exe,a[0],a[1],o,a[2]],capture_output=True,text=True,timeout=50); os.remove(p)
    return i,c.returncode,(c.stdout+c.stderr)[-400:] if c.returncode not in (0,1) or 'runtime error' in c.stderr else ''
with ThreadPoolExecutor(os.cpu_count()) as ex: R=list(ex.map(run,range(int(sys.argv[5]))))
print('ok',sum(x[1]==0 for x in R),'clean errors',sum(x[1]==1 for x in R)); [print('CRASH',*x) for x in R if x[2]]
