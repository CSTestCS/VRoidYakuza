"""Validates converted output with the independent yk_gmd_io reader, poses it, and renders a preview."""
import sys, struct, io, math, json
sys.path.insert(0,sys.argv[1])
import types; bpy=types.ModuleType('bpy'); sys.modules.setdefault('bpy',bpy)
import importlib.machinery, os
for m in ('yk_gmd_blender',):                      # skip the add-on's Blender-only __init__
    p=types.ModuleType(m); p.__path__=[os.path.join(sys.argv[1],m)]; sys.modules[m]=p
import numpy as np
from PIL import Image
_w=np.where
np.where=lambda c,*a:_w(c,*[x.astype(int) if getattr(x,"dtype",None)==np.uint8 else x for x in a])   # library predates NumPy 2
from yk_gmd_blender.gmdlib.io import *
from yk_gmd_blender.gmdlib import io as gio
from yk_gmd_blender.gmdlib.errors.error_reporter import StrictErrorReporter
from yk_gmd_blender.gmdlib.abstract.gmd_scene import depth_first_iterate
def unpar(b):
    E='>' if b[5] else '<'; nd,od,nf,of=struct.unpack_from(E+'4I',b,16); r={}
    for i in range(nf):
        n=b[32+64*nd+64*i:][:64].split(b'\0')[0].decode(); c,s,z,o=struct.unpack_from(E+'4I',b,of+32*i); r[n]=(c,b[o:o+z])
    return r
def scene(data):
    er=StrictErrorReporter(set()); vp,hd,fd=gio.read_gmd_structures(data,er)
    return gio.read_abstract_scene_from_filedata_object(vp,gio.FileImportMode.SKINNED,gio.VertexImportMode.IMPORT_VERTICES,fd,er),fd
out,vis,png=sys.argv[2:5]; base=json.load(open(sys.argv[5])) if len(sys.argv)>5 else {}
F=unpar(open(vis,'rb').read()); S,fd=scene(F['c_cm_kiryu.gmd'][1]); bones={n.name:n for _,n in depth_first_iterate(S.overall_hierarchy.roots) if n.name and not n.name.startswith('[')}
G,_=scene(unpar(open(out+'/bone.par','rb').read())['c_cm_bonv.gmd'][1]); sk={n.name:n for _,n in depth_first_iterate(G.overall_hierarchy.roots)}
assert list(unpar(open(out+'/bone.par','rb').read()))==['c_am_bone.gmd','c_cm_bone.gmd','c_cm_bonv.gmd','c_cw_bone.gmd']
W=lambda n:np.array(n.world_pos)[:3]
for n,b in bones.items():
    assert np.abs(np.array(b.matrix@b.world_pos)[:3]).max()<1e-4,(n,b.matrix@b.world_pos)
    assert np.abs(W(b)-W(sk[n])).max()<1e-4,n
objs=[n for _,n in depth_first_iterate(S.overall_hierarchy.roots) if n.name.startswith('[')]
def M4(q,p): m=np.eye(4); m[:3,:3]=np.array(q.to_matrix()); m[:3,3]=p; return m
def pose(rots,skel):
    R={}
    def go(n,P):
        m=P@M4(n.rot,np.array(n.pos)[:3]); 
        if n.name in rots:
            a,ax=rots[n.name]; k=np.array(ax,float); k/=np.linalg.norm(k); K=np.array([[0,-k[2],k[1]],[k[2],0,-k[0]],[-k[1],k[0],0]]); r=np.eye(4); r[:3,:3]=np.eye(3)+math.sin(a)*K+(1-math.cos(a))*K@K; t=np.eye(4); t[:3,3]=m[:3,3]; m=t@r@np.linalg.inv(t)@m
        R[n.name]=m; [go(c,m) for c in n.children]
    [go(r,np.eye(4)) for r in skel.overall_hierarchy.roots]; return R
def skinned(rots,skel,lod='[l0]'):
    R=pose(rots,skel); T=[]
    for o in objs:
        if not o.name.startswith(lod): continue
        for m in o.mesh_list:
            tr=np.array(m.triangles.triangle_list).reshape(-1,3); v=m.vertices_data
            if len(tr)<2: continue
            assert len(m.relevant_bones)<=32; sm=[R[b.name]@np.array(b.matrix) for b in m.relevant_bones]
            p=np.c_[v.pos[:,:3],np.ones(len(v.pos))]; q=np.zeros((len(p),3)); w=v.weight_data; assert np.abs(w.sum(1)-1).max()<1e-3
            for k in range(4): q+=w[:,k:k+1]*np.einsum('nij,nj->ni',np.array(sm)[v.bone_data[:,k]],p)[:,:3]
            strips=m.triangles.triangle_strips_reset; st=np.array([x for x in strips if x!=0xffff]).reshape(-1,3); assert (st==tr).all()
            ns=m.triangles.triangle_strips_noreset; ft=[]
            for i in range(len(ns)-2):
                a,b,c=ns[i:i+3]
                if len({a,b,c})==3: ft.append((b,a,c) if i&1 else (a,b,c))
            canon=lambda t:min((t[i],t[(i+1)%3],t[(i+2)%3]) for i in range(3)); tr=np.array([t for t in tr.tolist() if len(set(t))==3]); assert [canon(t) for t in ft]==[canon(tuple(t)) for t in tr.tolist()]
            T.append((q,tr,v.uvs[0],m.attribute_set.texture_diffuse,m.attribute_set.shader.name[:4]=='sd_b',v.normal[:,:3]))
    return T
I=skinned({},G); assert I, 'no avatar'; assert len(skinned({},G,'[l1]'))==len(I)
P=np.concatenate([t[0] for t in I]); tris=sum(len(t[1]) for t in I); fw=np.concatenate([np.einsum('ij,ij->i',np.cross(q[t[:,1]]-q[t[:,0]],q[t[:,2]]-q[t[:,0]]),n[t].sum(1)) for q,t,_,_,_,n in I])
L=lambda a,b:float(np.linalg.norm(W(bones[a])-W(bones[b])))
info=dict(ymin=float(P[:,1].min()),ymax=float(P[:,1].max()),tris=tris,meshes=len(I),winding_ok=float((fw>=0).mean()),upper_arm=L('ude1_l_n','ude2_l_n'),forearm=L('ude2_l_n','ude3_l_n'),thigh=L('asi1_l_n','asi2_l_n'),shin=L('asi2_l_n','asi3_l_n'),center=W(bones['center_c_n']).tolist(),hips=W(bones['ketu_c_n']).tolist())
print(json.dumps(info))
H,_=scene(F['c_cm_kiryu_face.gmd'][1]); assert all(len(m.triangles.triangle_list)<=3 for _,o in depth_first_iterate(H.overall_hierarchy.roots) if o.name.startswith('[') for m in o.mesh_list)
def render(T,Wd=440,Ht=880):
    img=np.full((Ht,Wd,3),70.); zb=np.full((Ht,Wd),-1e9); tx={}
    for q,tr,uv,t,al,nr in T:
        if t not in tx: tx[t]=np.array(Image.open(io.BytesIO(F[t+'.dds'][1])).convert('RGBA')).astype(float)
        X=tx[t]; fz=1 if W(bones['asi4_l_n'])[2]>W(bones['asi3_l_n'])[2] else -1
        s=np.c_[Wd/2+q[:,0]*fz*Ht/2.1,Ht*.95-q[:,1]*Ht/2.1,q[:,2]*fz]
        for a,b,c in tr:
            A,B,C=s[a],s[b],s[c]; x0,x1=int(max(0,min(A[0],B[0],C[0]))),int(min(Wd-1,max(A[0],B[0],C[0])))+1; y0,y1=int(max(0,min(A[1],B[1],C[1]))),int(min(Ht-1,max(A[1],B[1],C[1])))+1
            d=(B[0]-A[0])*(C[1]-A[1])-(C[0]-A[0])*(B[1]-A[1])
            if abs(d)<1e-9 or x1<=x0 or y1<=y0: continue
            gx,gy=np.meshgrid(np.arange(x0,x1)+.5,np.arange(y0,y1)+.5); w1=((gx-A[0])*(C[1]-A[1])-(C[0]-A[0])*(gy-A[1]))/d; w2=((B[0]-A[0])*(gy-A[1])-(gx-A[0])*(B[1]-A[1]))/d; w0=1-w1-w2; ok=(w0>=0)&(w1>=0)&(w2>=0)
            if not ok.any(): continue
            z=w0*A[2]+w1*B[2]+w2*C[2]; zz=zb[y0:y1,x0:x1]; ok&=z>=zz-(.0008 if al else 0)
            u=w0*uv[a][0]+w1*uv[b][0]+w2*uv[c][0]; v=w0*uv[a][1]+w1*uv[b][1]+w2*uv[c][1]; c4=X[np.clip((v*X.shape[0]).astype(int),0,X.shape[0]-1),np.clip((u*X.shape[1]).astype(int),0,X.shape[1]-1)]
            al4=c4[...,3:]/255 if al else np.ones_like(c4[...,3:]); n=nr[a]; sh=.75+.25*max(0,n[1]*.4+n[2]*fz*.8); r=img[y0:y1,x0:x1]; r[ok]=(r*(1-al4)+c4[...,:3]*sh*al4)[ok]; zz[ok&(al4[...,0]>.5)]=z[ok&(al4[...,0]>.5)]
    return img.astype(np.uint8)
if png!='-':
    fz=1 if W(bones['asi4_l_n'])[2]>W(bones['asi3_l_n'])[2] else -1
    act={'ude1_l_n':(1.2,(-fz,0,0)),'ude2_l_n':(1.0,(-fz,0,0)),'ude1_r_n':(.5,(0,0,1 if W(bones['ude1_r_n'])[0]>0 else -1)),'asi1_l_n':(.9,(-fz,0,0)),'asi2_l_n':(1.1,(fz,0,0)),'kosi_c_n':(.15,(fz,0,0))}
    base={b.name:b for _,b in depth_first_iterate(scene(unpar(open(out+'/bone.par','rb').read())['c_am_bone.gmd'][1])[0].overall_hierarchy.roots)} if 0 else None
    Image.fromarray(np.hstack([render(I),render(skinned(act,G))])).save(png)
