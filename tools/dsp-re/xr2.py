import re,sys,pickle
W=sys.argv[1]
L=pickle.load(open(W+'/L.pkl','rb'))
strs={int(l.split()[0],16):l.split(None,1)[1].rstrip() for l in open(W+'/dstrings.txt') if len(l.split())>1}
lo={}; refs={}
for a,t in L:
    m=re.match(r'(?:\|\| )?(?:\[!?\w+\] )?mvk(?:l)? \.\w+ (-?\d+),(\w+)$',t)
    if m: lo[m.group(2)]=(int(m.group(1))&0xffff,a)
    m=re.match(r'(?:\|\| )?(?:\[!?\w+\] )?mvkh \.\w+ (-?\d+),(\w+)$',t)
    if m and m.group(2) in lo and a-lo[m.group(2)][1]<160:
        v=(int(m.group(1))&0xffff0000)|lo[m.group(2)][0]; refs.setdefault(v,[]).append(a)
pickle.dump(refs,open(W+'/refs2.pkl','wb'))
