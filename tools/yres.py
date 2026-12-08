#!/usr/bin/env python3
"""List the contents of YUKONRES (The Yukon Trail's resource archive), or dump entries.

usage: yres.py YUKONRES                      summary per resource type
       yres.py YUKONRES CBMP,PSND [bytes]    hex dump of every entry of these types
       yres.py YUKONRES CBMP 1001 out.bin    save one entry raw
"""
import struct, sys, collections

def read_dir(d):
    ntypes, nent = struct.unpack_from('>HH', d, 0x54)
    o = 0x58 + 8 * ntypes                 # type table: 4cc + two 16-bit fields (8 bytes each)
    ents = []
    for _ in range(nent):                 # entries: 4cc, id, size, offset (14 bytes, big-endian)
        t = d[o:o + 4].decode('latin1')
        rid, size, off = struct.unpack_from('>HII', d, o + 4)
        ents.append((t, rid, size, off)); o += 14
    return ents

def main():
    d = open(sys.argv[1], 'rb').read()
    ents = read_dir(d)
    if len(sys.argv) == 2:
        agg = collections.defaultdict(lambda: [0, 0])
        for t, rid, size, off in ents: agg[t][0] += 1; agg[t][1] += size
        for t in sorted(agg): print('%s %5d entries %10d bytes' % (t, agg[t][0], agg[t][1]))
        return
    want = sys.argv[2].split(',')
    if len(sys.argv) == 5:
        for t, rid, size, off in ents:
            if t == want[0] and rid == int(sys.argv[3]):
                open(sys.argv[4], 'wb').write(d[off:off + size]); print('saved', size, 'bytes'); return
        sys.exit('not found')
    n = int(sys.argv[3]) if len(sys.argv) > 3 else 64
    for t, rid, size, off in ents:
        if t in want:
            print(t, rid, size, hex(off))
            b = d[off:off + min(size, n)]
            for i in range(0, len(b), 16):
                print('  %04x' % i, b[i:i + 16].hex(' '))

if __name__ == '__main__':
    main()
