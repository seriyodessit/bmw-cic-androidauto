import pickle,sys
W=sys.argv[1]
refs=pickle.load(open(W+'/refs2.pkl','rb'))
strs={int(l.split()[0],16):l.split(None,1)[1].rstrip() for l in open(W+'/dstrings.txt') if len(l.split())>1}
for q in sys.argv[2:]:
    if q.startswith('0x'):
        v=int(q,16); print(q, [hex(x) for x in refs.get(v,[])]); continue
    for a,s in strs.items():
        if q.lower() in s.lower(): print(hex(a),s[:80],[hex(x) for x in refs.get(a,[])])
