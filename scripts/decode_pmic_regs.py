import re,sys
h=open(sys.argv[1]).read()
regs={}
for m in re.finditer(r'#define\s+MT6328_(\w+)\s+\(\(MT6328_PMIC_REG_BASE\+(0x[0-9A-Fa-f]+)\)\)',h): regs[m.group(1)]=int(m.group(2),16)
f={}
for m in re.finditer(r'#define\s+MT6328_PMIC_(\w+)_(ADDR|MASK|SHIFT)\s+(\S+)',h):
    f.setdefault(m.group(1),{})[m.group(2)]=m.group(3)
vals={}
for tok in open(sys.argv[2]).read().split('0')[0:0] or re.findall(r'([0-9a-f]{4}): ([0-9a-f]{4})',open(sys.argv[2]).read()):
    pass
for a,v in re.findall(r'([0-9a-f]{4}): ([0-9a-f]{4})',open(sys.argv[2]).read()): vals[int(a,16)]=int(v,16)
lo,hi=int(sys.argv[3],16),int(sys.argv[4],16)
out=[]
for n,d in f.items():
    a=d.get('ADDR','')
    a=a.replace('MT6328_','')
    addr=regs.get(a) if a in regs else (int(a,16) if a.startswith('0x') else None)
    if addr is None or not(lo<=addr<=hi) or addr not in vals: continue
    mask=int(d['MASK'],16); sh=int(d['SHIFT'],0)
    out.append((addr,sh,n,(vals[addr]>>sh)&mask))
for a,s,n,v in sorted(out): print(f"{a:04x}[{s:2}] {n:28} = {v:#x}")
