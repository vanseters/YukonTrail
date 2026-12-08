# Reference decoder for the CBMP image codec in YUKONRES (MECC "CUpk": 8x8 tiles).
# Recovered from the Macintosh build (68k CODE 12, CCbmp::Unpack). The port itself does not use this:
# the original game code decodes its own images. decompress(data) -> list of 64-byte tiles,
# untile(tiles, w, h) -> 8-bit indexed pixels (tiles run top-to-bottom, then left-to-right).
import struct
class Bits:
    def __init__(s, data): s.d=data+b'\0'*16
    def get(s,pos,n):
        if n==0: n=32
        v=0
        for i in range(n):
            p=pos+i; v=(v<<1)|((s.d[p>>3]>>(7-(p&7)))&1)
        return v
    def peek32(s,pos): return s.get(pos,32)
def bffo_reg(val32, off, width):
    # bfffo on register: returns (index_abs, found)
    for i in range(width):
        if (val32>>(31-((off+i)&31)))&1: return off+i, True
    return off+width, False
def simple(B,pos,bits,n,out):
    for i in range(n): out.append(B.get(pos,bits)); pos+=bits
    return pos
def dec73f0(B,pos,a,b,mx,n,out):
    K=1<<a; half=K//2; hb=half<<b
    if K>mx: return simple(B,pos,a,n,out)
    E=((mx-half-hb)>>(a+b-2))+2
    if E>32: E=32
    d6=a-1; d7=a+b-2; a3=((E-1)<<d7)+half
    for _ in range(n):
        d1=B.peek32(pos)
        if d1&0x80000000:
            pos+=d6+1
            v=0 if d6==0 else (d1>>(32-1-d6))&((1<<d6)-1)
            out.append(v&0xff)
        else:
            idx,found=bffo_reg(d1,0,E)
            if not found:
                pos+=E+d7+1
                v=((d1<<E)&0xffffffff)>>(32-(d7+1)) if E<32 else 0
                # bfextu d1{E:d7+1} with wrap
                v=0
                for i in range(d7+1): v=(v<<1)|((d1>>(31-((E+i)&31)))&1)
                out.append((v+a3)&0xff)
            else:
                d3=idx-1; d5=idx+1
                pos+=d5+d7
                if d7:
                    r=0
                    for i in range(d7): r=(r<<1)|((d1>>(31-((d5+i)&31)))&1)
                    d3=(d3<<d7)+r
                out.append((d3+half)&0xff)
    return pos
def dec7512(B,pos,a,b,mx,n,out):
    K=1<<a; M=1<<b
    if mx<K: return simple(B,pos,a,n,out)
    if n==0: return pos
    if a==1 and b==1:
        cap=min(mx,32); rem=n
        while True:
            first=B.get(pos,1)
            if first==0:
                w=rem&31 or 32
                z=w
                for i in range(w):
                    if B.get(pos+i,1): z=i; break
                pos+=z; rem-=z
                out.extend([0]*z)
                if rem==0: return pos
            else:
                d5=(~B.peek32(pos))&0xffffffff
                w=cap&31 or 32
                idx,found=bffo_reg(d5,0,w)
                d3=idx
                if found: pos+=1
                out.append(d3&0xff); pos+=d3; rem-=1
                if rem<=0: return pos
    base=mx-(K-1)
    for _ in range(n):
        v=B.get(pos,a); pos+=a
        if v==K-1:
            d5=base
            while True:
                c=B.get(pos,b); v+=c; pos+=b
                if c!=M-1: break
                d5-=(M-1)
                if d5<=0: break
        out.append(v&0xff)
    return pos
def blocksyms(S,B,pos):
    syms,selbits=S
    if not selbits: return pos,syms
    sel=B.get(pos,selbits); pos+=selbits
    if sel==0: return pos,syms
    if sel==1:
        n=B.get(pos,6); pos+=6
        a=B.get(pos,3)+1; pos+=3; b=B.get(pos,3)+1; pos+=3
        L=[]; pos=dec73f0(B,pos,a,b,len(syms)-1,n,L)
        idx=0; res=[]
        for v in L: idx+=v; res.append(syms[idx]); idx+=1
        return pos,res
    if sel==2:
        n=B.get(pos,6); pos+=6
        a=B.get(pos,3)+1; pos+=3; b=B.get(pos,3)+1; pos+=3
        L=[]; pos=dec73f0(B,pos,a,b,len(syms)-1,n,L)
        L+= [0]*4
        d3=L[0]; res=[syms[d3]]; k=1; d5=n
        d5=(d5-1)&0xff
        while d5>0:
            if L[k]==0:
                k+=1; d3=L[k]; k+=1; res.append(syms[d3]); d5=(d5-1)&0xff
            else:
                d3=(d3+L[k])&0xff; k+=1; res.append(syms[d3])
            d5=(d5-1)&0xff
        return pos,res
    raise ValueError('sel3')
def decblock(S,B,pos,out):
    mode=B.get(pos,2); pos+=2
    rep=0
    if mode==2:
        p=B.get(pos,24); pos+=24
        _,_=decblock(S,B,p,out); return pos,0
    if mode==3:
        v=B.get(pos,8); pos+=8
        f=B.get(pos,1); pos+=1
        if f: rep=B.get(pos,16); pos+=16
        out[:]=[v]*64; return pos,rep
    pos,L=blocksyms(S,B,pos)
    a=B.get(pos,3)+1; pos+=3; b=B.get(pos,3)+1; pos+=3
    vals=[]
    if mode==1: pos=dec73f0(B,pos,a,b,len(L)-1,64,vals)
    else: pos=dec7512(B,pos,a,b,len(L)-1,64,vals)
    out[:]=[L[v] if v<len(L) else 0 for v in vals]
    return pos,rep
def decompress(data):
    hs=struct.unpack_from('<H',data,0)[0]; flags=data[3]
    size=struct.unpack_from('<I',data,8)[0]
    p=hs; syms=list(range(256)); selbits=0
    if flags&1:
        n=data[p]+1; syms=list(data[p+1:p+1+n]); p+=1+n; selbits=2
    B=Bits(data[p:])
    nb=(size+63)//64; pos=0; blocks=[]
    while nb>0:
        out=[]
        pos,rep=decblock((syms,selbits),B,pos,out)
        while True:
            blocks.append(bytes(out)); nb-=1; rep-=1
            if rep<0 or nb<=0: break
    return blocks
def untile(blocks,w,h):
    W=(w+7)&~7; H=(h+7)&~7
    img=bytearray(W*H)
    x=y=0
    for blk in blocks:
        for r in range(8):
            if y+r<H: img[(y+r)*W+x:(y+r)*W+x+8]=blk[r*8:r*8+8]
        y+=8
        if y>=h: y=0; x+=8
    return img,W,H
