#!/usr/bin/env python3
"""Host-only tests with a synthetic ECT, simulated fuse reader, and rev02 DTB."""
import ctypes as c, struct, subprocess, sys, tempfile
from pathlib import Path

root=Path(__file__).resolve().parent
source=(root/'p580-asv.c').read_text()
start=source.index('static const unsigned char *ect =')
source=source[:start]+'''static const unsigned char *ect;
static uint32_t simulated[4];
static int smc_read(unsigned long addr, uint32_t *v) {
    *v=simulated[(addr-ASV_FUSES)/4]; return 0;
}
''' +source[source.index('/* bounds-checked'):]
source=source.replace('#include "loader.h"','#include <string.h>')+'''
int simulate(void *dt, unsigned char *table, uint32_t flags) {
    ect=table; simulated[3]=flags; return p580_asv(dt);
}
'''
def u32(*values):return struct.pack('<'+'I'*len(values),*values)
def directory(prefix,items):
    def name(s):
        b=s.encode()+b'\0'
        return u32(len(s))+b.ljust((len(b)+3)&~3,b'\0')
    head=prefix+u32(len(items));offset=len(head)+sum(len(name(k))+4 for k in items)
    data=bytearray()
    for k,v in items.items():
        head+=name(k)+u32(offset+len(data));data.extend(v)
    return head+data

def ect(cpu=139, gpu=119, mif=120):
    a={}; g={}
    for dom,rates,volts in [('cpucl0',[1248,1144,902,839,757,676],[cpu,132,118,114,111,107]),
                             ('cpucl1',[1248,1144,902,839,757,676],[139,132,118,114,111,107]),
                             ('g3d',[343,450,545,676],[96,102,109,gpu]),('mif',[902],[mif]),
                             ('int',[400],[118]),('disp',[400],[119])]:
        a['dvfs_'+dom]=u32(4,len(rates),1,*rates,0,0,0,*([1]*len(rates)))+b''.join(bytes([v])*4 for v in volts)
        g['SSA_'+dom.upper()]=u32(12,1,*([0]*12))
    return directory(b'PARA'+bytes(8),{'ASV':directory(u32(3,0),a),'GEN':directory(bytes(8),g)}).ljust(0x14000,b'\0')

with tempfile.TemporaryDirectory() as td:
    d=Path(td);(d/'test.c').write_text(source)
    subprocess.run(['cc','-shared','-fPIC','-O2','-Wall','-Werror',str(d/'test.c'),'-lfdt','-o',str(d/'test.so')],check=True)
    test=c.CDLL(str(d/'test.so')).simulate
    test.argtypes=[c.c_void_p,c.c_void_p,c.c_uint32];test.restype=c.c_int
    raw=Path(sys.argv[1]).read_bytes()
    def run(data,flags=128):
        dt=c.create_string_buffer(raw,len(raw));result=test(dt,data,flags)
        if result<0:assert dt.raw==raw
        (d/'board.dtb').write_bytes(dt.raw)
        return result
    def values(path):
        return list(map(int,subprocess.check_output(['fdtget','-tu',d/'board.dtb',path,'opp-microvolt']).split()))
    assert run(ect())==775000
    assert run(ect(cpu=144,mif=128))==825000
    assert values('/opp-table-cpucl0/opp-1248000000')==[925000]*3
    assert values('/opp-table-cpucl1/opp-1248000000')==[893750,893750,925000]
    assert values('/soc@0/gpu@11400000/opp-table/opp-343000000')==[825000]
    assert run(ect(gpu=132))==850000
    for data,flags in [(bytes(0x14000),128),(ect(),0),(ect(cpu=190),128),(ect(mif=153),128),(ect(cpu=0),128),(ect().replace(b'SSA_G3D',b'BAD_G3D'),128)]:
        assert run(data,flags)<0
    print('PASS: baseline, asymmetric CPU, shared MIF and GPU votes; six invalid inputs rejected unchanged')
