import os
from dolphin import event, memory
OUT=os.environ.get("HARNESS_DIR",".")+"/bench_out.txt"
import os
H=os.environ.get("HARNESS_DIR",".")
exec(open(H+"/syms.py").read())

def log(s):
    with open(OUT,"a") as f: f.write(s+"\n")
vi=0; last=-1
while True:
    await event.frameadvance()
    vi+=1
    c=memory.read_u32(CUR); m=memory.read_u32(MAX)
    if c!=last and c>0 and c%50==0:
        log("DS %d VI %d us=%d heapUsed=%d arena=%d free=%d a2free=%d a2=%08x..%08x a1=%08x..%08x" % (c,vi,memory.read_u64(ACC),memory.read_u32(HU),memory.read_u32(HA),memory.read_u32(HF),memory.read_u32(A2F),memory.read_u32(A2L),memory.read_u32(A2H),memory.read_u32(A1L),memory.read_u32(A1H))); last=c
    if m>0 and c>=m:
        log("DONE DS %d VI %d" % (c,vi))
        while True: await event.frameadvance()
