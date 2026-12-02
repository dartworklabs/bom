# mkico.py out.ico png...  : packs PNG images (square, <=256) into one .ico
import struct, sys
pngs = [open(p, 'rb').read() for p in sys.argv[2:]]
def size(d): return struct.unpack('>II', d[16:24])
hdr = struct.pack('<HHH', 0, 1, len(pngs)); off = 6 + 16*len(pngs); dirs = b''
for d in pngs:
    w, h = size(d)
    dirs += struct.pack('<BBBBHHII', w % 256, h % 256, 0, 0, 1, 32, len(d), off); off += len(d)
open(sys.argv[1], 'wb').write(hdr + dirs + b''.join(pngs))
