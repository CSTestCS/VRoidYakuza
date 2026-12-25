"""Writes an original box mannequin in the Old Engine file formats (no game data involved)."""
import struct, sys, os, zlib, math, io
import numpy as np
from PIL import Image

def cs(t): b=t.encode(); return (sum(b)&0xffff, b.ljust(30,b'\0'))
def skeleton(left, fwd, arm=40, wide=.19):
    # name, parent, world position for the left side (x mirrored for right); arms hang at 40 degrees
    a=math.radians(arm); ca,sa=math.cos(a),math.sin(a); sh=(wide,1.50)
    arm=lambda d,z=0: (sh[0]+ca*d, sh[1]-sa*d, z)
    B=[('center_n',None,(0,0,0)),('center_c_n','center_n',(0,1.0,0)),('ketu_c_n','center_c_n',(0,.98,0)),('kosi_c_n','center_c_n',(0,1.08,0)),
       ('mune_c_n','kosi_c_n',(0,1.28,0)),('kubi_c_n','mune_c_n',(0,1.56,0)),('face_c_n','kubi_c_n',(0,1.64,.01)),('jaw_c_n','face_c_n',(0,1.66,.05))]
    for s,m in (('l',1),('r',-1)):
        q=lambda p:(p[0]*m,p[1],p[2])
        B+=[(f'kata_{s}_n','mune_c_n',q((.05,1.50,0))),(f'ude1_{s}_n',f'kata_{s}_n',q(arm(0))),(f'ude2_{s}_n',f'ude1_{s}_n',q(arm(.30))),(f'ude3_{s}_n',f'ude2_{s}_n',q(arm(.57))),(f'buki_{s}_n',f'ude3_{s}_n',q(arm(.65,.03)))]
        for fn,z,l in (('hito',.035,.10),('naka',.01,.10),('kusu',-.015,.095),('koyu',-.035,.09)):
            for k in range(3): B.append((f'{fn}{k+1}_{s}_n', f'ude3_{s}_n' if k==0 else f'{fn}{k}_{s}_n', q(arm(.57+l+.03*k,z))))
        for k in range(3): B.append((f'oya{k+1}_{s}_n', f'ude3_{s}_n' if k==0 else f'oya{k}_{s}_n', q(arm(.60+.03*k,.04+.02*k))))
        B+=[(f'asi1_{s}_n','ketu_c_n',q((.09,.93,0))),(f'asi2_{s}_n',f'asi1_{s}_n',q((.10,.50,.01))),(f'asi3_{s}_n',f'asi2_{s}_n',q((.11,.09,-.02))),(f'asi4_{s}_n',f'asi3_{s}_n',q((.11,.02,.11)))]
    return [(n,p,(w[0]*left,w[1],w[2]*fwd)) for n,p,w in B]

FL=lambda:(3)|(1<<4)|(2<<7)|(1<<9)|(1<<10)|(2<<11)|(1<<13)|(2<<14)|(1<<21)|(2<<22)|(1<<27)|(2<<28)|(0x5<<0<<32 & 0)  # base; uv slots added below
def flags():
    f=FL(); slots=[0b0100,0b0000]+[15]*6          # uv0 half2, uv1 float2
    for i,s in enumerate(slots): f|=s<<(32+4*i)
    return f
def gmd(name, bones, objs, be, vbe, rotate_bones=False):
    """objs: list of (object name, [ (shader, [8 tex], boxes) ])"""
    E='>' if be else '<'; V='>' if vbe else '<'; P=lambda f,*a: struct.pack(E+f,*a)
    names=[]; ni=lambda n:(names.append(n) or len(names)-1) if n not in names else names.index(n)
    idx={b[0]:i for i,b in enumerate(bones)}; kids={i:[] for i in range(len(bones))}; roots=[]
    for i,b in enumerate(bones): (kids[idx[b[1]]] if b[1] else roots).append(i)
    order=[]; 
    def dfs(i): order.append(i); [dfs(c) for c in kids[i]]
    for r in roots: dfs(r)
    pos={o:k for k,o in enumerate(order)}; nodes=b''; mats=b''
    def rotm(i): 
        if not rotate_bones or not bones[i][1]: return np.eye(3)
        t=.3*((i*7)%5-2); c,s=math.cos(t),math.sin(t); return np.array([[c,0,s],[0,1,0],[-s,0,c]])
    for o in order:
        n,p,w=bones[o]; pi=idx[p] if p else None; R=rotm(o); Rp=rotm(pi) if p else np.eye(3); pw=np.array(bones[pi][2]) if p else np.zeros(3)
        l=Rp.T@(np.array(w)-pw); t=.3*((o*7)%5-2) if (rotate_bones and p) else 0; tp=.3*((pi*7)%5-2) if (rotate_bones and p and bones[pi][1]) else 0
        q=(0,math.sin((t-tp)/2),0,math.cos((t-tp)/2)); sib=-1
        if p: k=kids[pi]; j=k.index(o); sib=pos[k[j+1]] if j+1<len(k) else -1
        op=3 if (not kids[o] and (not p or sib>=0)) else 2 if not kids[o] else 0 if p and sib<0 else 1
        nodes+=P('8i',pos[o],pos[kids[o][0]] if kids[o] else -1,sib,-1,pos[o],op,ni(n),0)+P('20f',*l,0,*q,1,1,1,0,*w,1,0,0,0,0)+P('4I',0,0,0,0)
        inv=np.eye(4); inv[:3,:3]=R.T; inv[:3,3]=-R.T@np.array(w); mats+=P('16f',*inv.T.reshape(-1))
    nb=len(bones); vd=b''; ind=[]; meshes=[]; tex=[]; sh=[]; attrs=[]; mlist=b''; nv=0
    ti=lambda t:-1 if not t else (tex.append(t) or len(tex)-1) if t not in tex else tex.index(t)
    for oi,(on,parts) in enumerate(objs):
        nodes+=P('8i',nb+oi,-1,-1,oi,-1,3,ni(on),2)+P('20f',0,0,0,0,0,0,0,1,1,1,1,0,0,0,0,1,0,0,0,0)+P('4I',0,0,0,0)
        for shader,tx,boxes in parts:
            if shader not in sh: sh.append(shader)
            key=(shader,tuple(tx)); 
            if key not in attrs: attrs.append(key)
            pal=sorted({pos[idx[b]] for b,_,_ in boxes}); base=nv; ii=[]
            for b,c0,c1 in boxes:
                for ax in range(3):
                    for sg in (0,1):
                        q=[]; 
                        for u,v in ((0,0),(1,0),(1,1),(0,1)):
                            p=[0,0,0]; p[ax]=(c0,c1)[sg][ax]; p[(ax+1)%3]=(c0,c1)[u][(ax+1)%3]; p[(ax+2)%3]=(c0,c1)[v][(ax+2)%3]
                            n=[0,0,0]; n[ax]=1 if sg else -1; q.append(nv-base); nb8=lambda x:int(round((x*.5+.5)*255))
                            vd+=struct.pack(V+'3f',*p)+bytes([255,0,0,0, pal.index(pos[idx[b]]),0,0,0])+bytes([nb8(x) for x in n]+[255])+bytes([255,128,128,255])+bytes([200,210,220,255])+struct.pack(V+'2e2f',u,v,.25,.75); nv+=1
                        ii+= [q[0],q[1],q[2],q[0],q[2],q[3]] if sg else [q[0],q[2],q[1],q[0],q[3],q[2]]
            segs=[]
            for s in (ii,ii[:3],sum([ii[k:k+3]+[0xffff-base] for k in range(0,len(ii),3)],[])): segs+=[len(s),len(ind)]; ind+= [x+base for x in s]
            meshes.append([attrs.index(key),nv-base,segs,len(pal),len(mlist),nb+oi,oi,base]); mlist+=bytes([len(pal)]+pal)
    meshes.sort(key=lambda m:m[0]); mb=b''; draw=b''; ob=b''; ab=b''
    for i,m in enumerate(meshes): mb+=P('16I',i,m[0],0,m[1],*m[2],m[3],m[4],m[5],m[6],0,m[7])
    bbox=P('12f',0,.93,0,1.1,.9,.93,.3,0,0,0,0,1)
    for oi in range(len(objs)):
        l=[i for i,m in enumerate(meshes) if m[6]==oi]; ob+=P('4I',oi,nb+oi,nb+oi,len(draw))+bbox; draw+=P('2H',len(l),0)+b''.join(P('2H',meshes[i][0],i) for i in l)
    for ai,(s,tx) in enumerate(attrs):
        l=[i for i,m in enumerate(meshes) if m[0]==ai]; ab+=P('6I4H',ai,0,sh.index(s),l[0],len(l),8,1,0,1,0)+b''.join(P('Hh',0,ti(t)) for t in tx)+P('16f',*[0]*16)
    st=len(vd)//nv; f=flags(); vb=P('2IQ4I',0,nv,f,0,len(vd),st,0); sts=lambda l:b''.join(P('H',cs(x)[0])+cs(x)[1] for x in l)
    secs=[(nodes,128),(ob,64),(mb,64),(ab,128),(P('e2B8B4B',10,0,0,255,255,255,0,255,255,255,255,0,0,0,0),16),(mats,64),(vb,32),(vd,1),(sts(tex),32),(sts(sh),32),(sts(names),32),(P(f'{len(ind)}H',*ind),2),(draw,1),(mlist,1)]
    tail=[(P('32f',*[0]*32)*len(attrs),128),(P(f'{len(roots)+len(objs)}H',*[pos[r] for r in roots],*[nb+i for i in range(len(objs))]),2),(P('32I',*[0]*32)*len(attrs),128)]
    head=b'GSGM'+bytes([2 if vbe else 0,1 if be else 0])+b'\0\0'; body=b''; ptr=[]
    for d,z in secs+tail: ptr.append((256+len(body),len(d)//z)); body+=d
    pp=b''.join(P('2I',*x) for x in ptr[:14])+bbox+b''.join(P('2I',*x) for x in ptr[14:])+P('6I',0,0,0,0,0,0)
    return head+P('2I',0x3000B,256+len(body))+P('H',cs(name)[0])+cs(name)[1]+pp+body

def boxes(bones):
    w={b[0]:np.array(b[2]) for b in bones}; out=[]
    def seg(b,a,c,r): a,c=np.minimum(a,c)-r,np.maximum(a,c)+r; out.append((b,tuple(a),tuple(c)))
    seg('ketu_c_n',w['ketu_c_n'],w['kosi_c_n'],.1); seg('mune_c_n',w['kosi_c_n'],w['kubi_c_n'],.09)
    for s in 'lr':
        for a,b,r in (('ude1','ude2',.03),('ude2','ude3',.025),('ude3','naka2',.02),('asi1','asi2',.05),('asi2','asi3',.04)): seg(f'{a}_{s}_n',w[f'{a}_{s}_n'],w[f'{b}_{s}_n'],r)
        out.append((f'asi3_{s}_n',tuple(np.minimum(w[f'asi3_{s}_n'],w[f'asi4_{s}_n'])*[1,0,1]-[.04,0,.03]),tuple(np.maximum(w[f'asi3_{s}_n'],w[f'asi4_{s}_n'])+[.04,0,.03])))
    f=w['face_c_n']; head=[('face_c_n',tuple(f+[-.08,0,-.09]),(f[0]+.08,1.86,f[2]+.09))]
    return out,head
def dds(c):
    b=io.BytesIO(); Image.new('RGBA',(64,64),c).save(b,'DDS'); return b.getvalue()
def sllz(d,ver):
    if ver==1:
        o=bytearray()
        for i in range(0,len(d),8): o+=b'\0'+d[i:i+8]           # literals only: flag byte precedes the next 8 literals
        # the decoder refills the flag right after consuming the 8th bit, i.e. before the 8th literal
        o=bytearray(b'\0'); 
        for i,x in enumerate(d):
            if i%8==7: o+=b'\0'
            o.append(x)
        return b'SLLZ'+bytes([0,1])+struct.pack('<HII',16,len(d),len(o)+16)+bytes(o)
    o=b''
    for i in range(0,len(d),0x10000):
        c=d[i:i+0x10000]; z=zlib.compress(c); o+=struct.pack('>I',len(z)+5)[1:]+struct.pack('>H',len(c)-1)+z
    return b'SLLZ'+bytes([0,2])+struct.pack('<HII',16,len(d),len(o)+16)+o
def par(files,be=True,ver=1):
    E='>' if be else '<'; files=sorted(files.items()); n=len(files); od=32+64*(1+n); of=od+32; pos=(of+32*n+2047)&~2047
    o=b'PARC'+bytes([2,1 if be else 0,0,0])+struct.pack(E+'6I',0x20001,0,1,od,n,of)+b'.'.ljust(64,b'\0')+b''.join(k.encode().ljust(64,b'\0') for k,_ in files)
    o+=struct.pack(E+'8I',0,1,n,0,16,0,0,0); t=b''; d=b''
    for i,(k,v) in enumerate(files):
        c=ver and i%2==0; s=sllz(v,ver) if c else v; t+=struct.pack(E+'5I3I',0x80000000 if c else 0,len(v),len(s),pos+len(d),32,0,0,7); d+=s; d+=b'\0'*(-len(d)%2048)
    return (o+t).ljust(pos,b'\0')+d
def make(root, left=1, fwd=1, be=True, vbe=False, ver=1, rot=False, second=0):
    B=skeleton(left,fwd); body,head=boxes(B); T=lambda d,n=None,m=None:[d,None,m,None,None,n,None,None]
    suit=('sd_o1dzt[vf_atos]',T('c_cm_kiryu_body_di','c_cm_kiryu_body_tn','dummy_multi'),body); face=('sd_o1dzt[skin]',T('c_cm_kiryu_face_di','dummy_nmap'),head)
    hair=('sd_b1dzt',T('c_cm_kiryu_hair_di'),[(b,tuple(np.array(a)-.005),tuple(np.array(c)+[.005,0,.005])) for b,a,c in head])
    main=gmd('c_cm_kiryu',B,[('[l0]body',[suit]),('[l0]head',[face,hair]),('[l1]body',[suit])],be,vbe,rot)
    extra=gmd('c_cm_kiryu_face',B,[('[l0]face',[face])],be,vbe,rot); sk=gmd('c_cm_bone',B,[('[l0]dummy',[face])],be,vbe,rot)
    os.makedirs(root+'/chara/w64/adv/c_cm_kiryu',exist_ok=True); os.makedirs(root+'/chara/w64/adv/c_cm_other',exist_ok=True); os.makedirs(root+'/chara_common',exist_ok=True)
    m=par({'c_cm_kiryu.gmd':main,'c_cm_kiryu_face.gmd':extra,'c_cm_kiryu_body_di.dds':dds((20,90,160,255)),'c_cm_kiryu_body_tn.dds':dds((9,9,9,9)),'c_cm_kiryu_face_di.dds':dds((200,170,150,255)),'c_cm_kiryu_hair_di.dds':dds((40,30,20,200))},be,ver)
    if second:                 # a shirtless outfit with another rest pose
        B2=skeleton(left,fwd,65,.23); b2,_=boxes(B2); os.makedirs(root+'/chara/w64/auth/c_at_kiryu_naked',exist_ok=True)
        open(root+'/chara/w64/auth/c_at_kiryu_naked/mesh.par','wb').write(par({'c_at_kiryu_naked.gmd':gmd('c_at_kiryu_naked',B2,[('[l0]body',[(suit[0],suit[1],b2),face,hair])],be,vbe,rot),'c_cm_kiryu_body_di.dds':dds((20,90,160,255)),'c_cm_kiryu_face_di.dds':dds((200,170,150,255)),'c_cm_kiryu_hair_di.dds':dds((40,30,20,200))},be,ver))
    for p,d in (('chara/w64/adv/c_cm_kiryu/mesh.par',m),('chara/w64/adv/c_cm_other/mesh.par',m),('chara_common/bone.par',par({'c_am_bone.gmd':sk,'c_cm_bone.gmd':sk,'c_cw_bone.gmd':sk},be,ver))): open(root+'/'+p,'wb').write(d)
if __name__=='__main__':
    a=dict(x.split('=') for x in sys.argv[2:]); make(sys.argv[1],**{k:int(v) for k,v in a.items()})
