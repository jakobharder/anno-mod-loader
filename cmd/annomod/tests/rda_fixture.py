"""Independent RDA fixtures shared by archive CLI tests."""
import struct
import zlib


def archive(path, files, flags=0, legacy=False):
    width, header_size = (4, 1048) if legacy else (8, 792)
    integer = lambda value: value.to_bytes(width, 'little')
    def pack(data):
        if flags & 1:
            data = zlib.compress(data)
        if flags & 2:
            data = bytearray(data)
            state = 0xA2C2A if legacy else 0x71C71C71
            for i in range(0, len(data)-1, 2):
                state = (state * 214013 + 2531011) & 0xffffffff
                word = int.from_bytes(data[i:i+2], 'little') ^ ((state >> 16) & 0x7fff)
                data[i:i+2] = word.to_bytes(2, 'little')
        return bytes(data)
    payload = b''
    entries = b''
    for name, content in files.items():
        stored = content if flags & 4 else pack(content)
        offset = len(payload) if flags & 4 else header_size + len(payload)
        entries += name.encode('utf-16le').ljust(520, b'\0') + b''.join(integer(n) for n in (offset, len(stored), len(content), 0, 0))
        payload += stored
    if flags & 4:
        raw_size = len(payload)
        payload = pack(payload)
        trailer = integer(len(payload)) + integer(raw_size)
    else:
        trailer = b''
    packed_dir = pack(entries)
    offset = header_size + len(payload) + len(packed_dir) + len(trailer)
    header = bytearray(header_size)
    magic = 'Resource File V2.0'.encode('utf-16le') if legacy else b'Resource File V2.2'
    header[:len(magic)] = magic
    header[-width:] = integer(offset)
    block = struct.pack('<II', flags, len(files)) + integer(len(packed_dir)) + integer(len(entries)) + integer((1 << (width*8)) - 1)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(header + payload + packed_dir + trailer + block)
