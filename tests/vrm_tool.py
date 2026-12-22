"""proportions <vrm>: bone lengths. to_vrm0 <in> <out>: rewrites a VRM 1.0 file as an equivalent VRM 0.x one."""
import sys, json, struct, numpy as np
def load(p):
    b=open(p,'rb').read(); n=struct.unpack_from('<I',b,12)[0]; return json.loads(b[20:20+n]),b[20+n:]
g,rest=load(sys.argv[2]); hb=g['extensions']['VRMC_vrm']['humanoid']['humanBones'] if 'VRMC_vrm' in g['extensions'] else {x['bone']:x for x in g['extensions']['VRM']['humanoid']['humanBones']}
if sys.argv[1]=='proportions':
    par={c:i for i,n in enumerate(g['nodes']) for c in n.get('children',[])}
    def M(i):
        n=g['nodes'][i]; m=np.eye(4); x,y,z,w=n.get('rotation',[0,0,0,1]); m[:3,:3]=np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])@np.diag(n.get('scale',[1,1,1])); m[:3,3]=n.get('translation',[0,0,0]); return (M(par[i]) if i in par else np.eye(4))@m
    p=lambda b:M(hb[b]['node'])[:3,3]; L=lambda a,b:float(np.linalg.norm(p(a)-p(b))); print(json.dumps(dict(upper_arm=L('leftUpperArm','leftLowerArm'),forearm=L('leftLowerArm','leftHand'),thigh=L('leftUpperLeg','leftLowerLeg'),shin=L('leftLowerLeg','leftFoot'))))
else:
    e=g['extensions']; ren={'ThumbProximal':'ThumbIntermediate','ThumbMetacarpal':'ThumbProximal'}; out=[]
    for k,v in hb.items():
        for s in ('left','right'):
            for a,b in ren.items():
                if k==s+a: k=s+b; break
            else: continue
            break
        out.append({'bone':k,'node':v['node']})
    e.pop('VRMC_vrm'); e['VRM']={'humanoid':{'humanBones':out},'materialProperties':[{'shader':'VRM_USE_GLTFSHADER'} for _ in g['materials']]}
    s=g['scenes'][0]; g['nodes'].append({'name':'turned','rotation':[0,1,0,0],'children':s['nodes']}); s['nodes']=[len(g['nodes'])-1]   # VRM 0.x faces the other way
    j=json.dumps(g).encode(); j+=b' '*(-len(j)%4); open(sys.argv[3],'wb').write(b'glTF'+struct.pack('<II',2,20+len(j)+len(rest))+struct.pack('<I',len(j))+b'JSON'+j+rest)
