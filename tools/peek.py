import ctypes, ctypes.wintypes as wt, struct, sys
k=ctypes.WinDLL('kernel32',use_last_error=True); psapi=ctypes.WinDLL('psapi')
import subprocess
pid=int(subprocess.run(['powershell','-NoProfile','-Command','(Get-Process NAMS).Id'],capture_output=True,text=True).stdout.strip())
h=k.OpenProcess(0x0410,False,pid)
def rd(a,n):
    buf=ctypes.create_string_buffer(n); r=ctypes.c_size_t()
    ok=k.ReadProcessMemory(h,ctypes.c_void_p(a),buf,n,ctypes.byref(r)); return buf.raw[:r.value] if ok else None
mods=(ctypes.c_void_p*1024)(); need=wt.DWORD()
psapi.EnumProcessModulesEx(h,mods,ctypes.sizeof(mods),ctypes.byref(need),3)
M={}
for m in mods[:need.value//8]:
    nm=ctypes.create_unicode_buffer(520); psapi.GetModuleFileNameExW(h,ctypes.c_void_p(m),nm,520)
    class MI(ctypes.Structure): _fields_=[('b',ctypes.c_void_p),('s',wt.DWORD),('e',ctypes.c_void_p)]
    mi=MI(); psapi.GetModuleInformation(h,ctypes.c_void_p(m),ctypes.byref(mi),ctypes.sizeof(mi))
    M[nm.value]=(m,mi.s)
def find(sub):
    for n,v in M.items():
        if sub.lower() in n.lower(): return n,v
asr=find('NierASR'+chr(92)+'dinput8.dll'); print('ASR',asr)
base=asr[1][0]
# base path wstring at rva 0xdf0a8 (MSVC std::wstring: buf16/ptr, size, cap)
raw=rd(base+0xdf0a8,32); size,cap=struct.unpack_from('<QQ',raw,16)
s = raw[:16] if cap<8 else rd(struct.unpack_from('<Q',raw,0)[0],size*2)
print('basepath', s[:size*2].decode('utf-16le','replace'), size, cap)
# check NAMS.exe IAT entries
for name in ['NAMS.exe','game.bin']:
    r=find(chr(92)+name)
    if not r: print(name,'not loaded'); continue
    mb=r[1][0]; hdr=rd(mb,0x1000); pe=struct.unpack_from('<I',hdr,0x3c)[0]
    irva,isz=struct.unpack_from('<II',hdr,pe+24+112+8)
    i=0
    while True:
        d=rd(mb+irva+i*20,20); ilt,_,_,nrva,iat=struct.unpack('<IIIII',d)
        if nrva==0: break
        dll=rd(mb+nrva,64).split(b'\0')[0].decode()
        if dll.lower().startswith(('d3d','dxgi','dinput')):
            j=0
            while True:
                e=struct.unpack('<Q',rd(mb+(ilt or iat)+8*j,8))[0]
                if e==0: break
                fn=('#%d'%(e&0xffff)) if e>>63 else rd(mb+(e&0x7fffffff)+2,64).split(b'\0')[0].decode()
                tgt=struct.unpack('<Q',rd(mb+iat+8*j,8))[0]
                owner=[n.split(chr(92))[-1]+('(ASR)' if 'NierASR' in n else '') for n,(b,s) in M.items() if b<=tgt<b+s]
                print(name,dll,fn,hex(tgt),owner)
                j+=1
        i+=1
