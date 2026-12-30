import struct, sys
def records(path):
    d=open(path,'rb').read()
    magic,ver,gid,direc,nsg,o_open,o_cal,o_setup,o_links,crc,res=struct.unpack_from('<8s10I',d,0)
    off=48+(4*nsg+7)//8*8
    opn=d[off:off+o_open]; p=0; mods=set(); conns=[]; ctrls=[]
    while p < len(opn):
        iid,pid,size,err=struct.unpack_from('<4I',opn,p); data=opn[p+16:p+16+size]
        if pid==0x08001002:
            n=struct.unpack_from('<I',data,0)[0]; q=4
            for i in range(n):
                sg,cid,nm=struct.unpack_from('<3I',data,q); q+=12
                for k in range(nm): mods.add(struct.unpack_from('<2I',data,q+8*k)[1])
                q+=8*nm
        elif pid==0x08001004:
            n=struct.unpack_from('<I',data,0)[0]
            conns += [struct.unpack_from('<4I',data,4+16*k) for k in range(n)]
        elif pid==0x08001061:
            n=struct.unpack_from('<I',data,0)[0]; q=4
            for k in range(n):
                a,pa,b,pb,np_=struct.unpack_from('<5I',data,q); q+=20
                for j in range(np_):
                    prid,prsz=struct.unpack_from('<2I',data,q); q+=8+prsz
                ctrls.append((a,pa,b,pb))
        p+=(16+size+7)//8*8
    return mods, conns, ctrls
rx=records('stock-shape/voice-rx.bin'); tx=records('stock-shape/voice-tx.bin')
allm=rx[0]|tx[0]
for name,(mods,conns,ctrls) in (('rx',rx),('tx',tx)):
    for kind,lst in (('data',conns),('ctrl',ctrls)):
        for a,pa,b,pb in lst:
            where = 'inside' if a in mods and b in mods else ('cross' if a in allm and b in allm else 'DANGLING')
            if where!='inside': print(name,kind,f'{a:x}:{pa:x} -> {b:x}:{pb:x}',where)
    print(name,'inside data',sum(1 for a,pa,b,pb in conns if a in mods and b in mods),'ctrl',sum(1 for a,pa,b,pb in ctrls if a in mods and b in mods))
