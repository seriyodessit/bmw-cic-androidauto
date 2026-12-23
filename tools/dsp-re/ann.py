import re,sys,glob
W=sys.argv[1]
strs={int(l.split()[0],16):l.split(None,1)[1].rstrip() for l in open(W+'/dstrings.txt') if len(l.split())>1}
L=[]
for f in sorted(glob.glob(W+'/dsp/*.dis')):
    for l in open(f):
        m=re.match(r'([0-9a-f]{8}):\t([0-9a-f]{8}) \t(.*)',l)
        if m: L.append((int(m.group(1),16),m.group(3).strip()))
idx={a:i for i,(a,_) in enumerate(L)}
import pickle; pickle.dump(L,open(W+'/L.pkl','wb'))
def show(a,n):
    i=idx[a]; lo={}
    for a2,t in L[i:i+n]:
        cm=''
        m=re.match(r'(?:\|\| )?(?:\[!?\w+\] )?mvk(?:l)? \.\w+ (-?\d+),(\w+)$',t)
        if m: lo[m.group(2)]=int(m.group(1))&0xffff
        m=re.match(r'(?:\|\| )?(?:\[!?\w+\] )?mvkh \.\w+ (-?\d+),(\w+)$',t)
        if m and m.group(2) in lo:
            v=(int(m.group(1))&0xffff0000)|lo[m.group(2)]
            s=strs.get(v,'')
            cm='   ; =0x%08x %s'%(v,s[:70])
        print('%08x %s%s'%(a2,t,cm))
if __name__=='__main__' and len(sys.argv)>3: show(int(sys.argv[2],16),int(sys.argv[3]))
