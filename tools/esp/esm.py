# Read records out of an .esm/.esp (SSE): find a record by form id, its subrecords (decompressed).
import struct, zlib
class Plugin:
    def __init__(self, path):
        self.d = open(path, 'rb').read()
        self.index = {}
        self._scan(0, len(self.d))
    def _scan(self, start, end):
        i = start
        d = self.d
        while i < end:
            typ = d[i:i+4]
            size = struct.unpack_from('<I', d, i+4)[0]
            if typ == b'GRUP':
                self._scan(i+24, i+size)
                i += size
            else:
                flags, fid = struct.unpack_from('<II', d, i+8)
                self.index[fid] = (typ, i, size, flags)
                i += 24 + size
    def record(self, fid):
        typ, i, size, flags = self.index[fid]
        body = self.d[i+24:i+24+size]
        if flags & 0x40000:
            body = zlib.decompress(body[4:])
        return typ, flags, body
    def subrecords(self, fid):
        typ, flags, body = self.record(fid)
        out = []
        j = 0
        while j < len(body):
            st = body[j:j+4]; n = struct.unpack_from('<H', body, j+4)[0]
            out.append((st, body[j+6:j+6+n])); j += 6 + n
        return typ, flags, out
