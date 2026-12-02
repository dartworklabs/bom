# pngstrip.py file.png... : drop the eXIf metadata chunk macOS ImageIO adds; shipped icons need none
import struct, sys
for f in sys.argv[1:]:
    d = open(f, 'rb').read(); out = d[:8]; i = 8
    while i < len(d):
        n, t = struct.unpack('>I4s', d[i:i+8])
        if t != b'eXIf':
            out += d[i:i+12+n]
        i += 12 + n
    open(f, 'wb').write(out)
