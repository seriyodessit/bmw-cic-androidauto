"""dspmem.py IMG WORKDIR: TI boot table (BE words of LE memory) -> sections (secs.pkl), raw LE section
files >= 20000 bytes (dsp/<addr>.bin) and strings (dstrings.txt)."""
import struct,sys,pickle,re,os
img,W=sys.argv[1:3]; d=open(img,'rb').read(); o=4; secs=[]
while o+8<=len(d):
    size,addr=struct.unpack_from(">II",d,o)
    if size==0: break
    raw=d[o+8:o+8+((size+3)&~3)]
    secs.append((addr,b''.join(raw[i:i+4][::-1] for i in range(0,len(raw),4))[:size])); o+=8+((size+3)&~3)
pickle.dump(secs,open(os.path.join(W,'secs.pkl'),'wb'))
with open(os.path.join(W,'dstrings.txt'),'w') as f:
    for a,b in secs:
        if len(b)>=20000: open(os.path.join(W,'dsp','%08x.bin'%a),'wb').write(b)
        for m in re.finditer(rb'[\x20-\x7e\t\n]{5,}',b): f.write('%s %s\n'%(hex(a+m.start()),m.group().decode('latin1').replace('\n','\\n')))
