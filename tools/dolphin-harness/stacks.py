# usage: stacks.py nm prof.stack total_samples match_fn [N]
# Groups samples whose host PC is in a function matching match_fn by caller chain.
import sys,bisect,collections
nm,stk,tot,pat=sys.argv[1],sys.argv[2],int(sys.argv[3]),sys.argv[4]; N=int(sys.argv[5]) if len(sys.argv)>5 else 15
syms=[]
for l in open(nm):
    p=l.split(None,3)
    if len(p)==4 and p[2] in 'tTwW':
        syms.append((int(p[0],16),int(p[1],16),p[3].strip()))
syms.sort(); starts=[s[0] for s in syms]
def name(a):
    if not a: return '-'
    i=bisect.bisect_right(starts,a)-1
    if i>=0 and a<syms[i][0]+max(syms[i][1],4): return syms[i][2][:60]
    return '%08x'%a
agg=collections.Counter(); hit=0
for l in open(stk):
    f=l.split(); n=int(f[6]); a=[int(x,16) for x in f[:6]]
    if pat not in name(a[0]): continue
    hit+=n; agg[' <- '.join(name(x) for x in a[1:6] if x)]+=n
print('%s: %.2f%%'%(pat,100*hit/tot))
for k,n in agg.most_common(N): print('  %5.2f%% %s'%(100*n/tot,k[:260]))
