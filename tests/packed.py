"""packed.py <fixture dir> <game data dir>: packs the fixture's characters into one archive, like the 2025 release may do."""
import sys,os,struct,shutil
src,dst=sys.argv[1:3]; os.makedirs(dst+'/chara_common',exist_ok=True); shutil.copy(src+'/chara_common/bone.par',dst+'/chara_common/')
A=src+'/chara/w64/adv/'; chars=['c_am_filler']+sorted(os.listdir(A)); dirs=['.','ngen','adv','auth']+chars; f=[]; T=[(1,1,0,0),(2,2,0,0),(len(chars),4,0,0),(0,0,0,0)]
for c in chars: d=b'x'*5000 if c=='c_am_filler' else open(A+c+'/mesh.par','rb').read(); T.append((0,0,1,len(f))); f.append(d)
od=32+64*(len(dirs)+len(f)); of=od+32*len(dirs); pos=(of+32*len(f)+2047)&~2047; o=b'PARC'+bytes([2,1,0,0])+struct.pack('>6I',0x20001,0,len(dirs),od,len(f),of)+b''.join(x.encode().ljust(64,b'\0') for x in dirs)+b'mesh.par'.ljust(64,b'\0')*len(f)+b''.join(struct.pack('>8I',*t,16,0,0,0) for t in T); t=b''; d=b''
for x in f: t+=struct.pack('>8I',0,len(x),len(x),pos+len(d),32,0,0,7); d+=x+b'\0'*(-len(x)%2048)
open(dst+'/chara.par','wb').write((o+t).ljust(pos,b'\0')+d)
