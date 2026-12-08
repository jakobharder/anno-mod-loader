"""Independent RDA fixtures shared by archive CLI tests."""
import struct
import zlib


def archive(path, files, flags=0, legacy=False):
    archive_blocks(path, [(files, flags)], legacy)


def archive_blocks(path, blocks, legacy=False):
    width, header_size = (4, 1048) if legacy else (8, 792)
    integer = lambda value: value.to_bytes(width, 'little')
    def pack(data, flags):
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
    data = bytearray(header_size)
    magic = 'Resource File V2.0'.encode('utf-16le') if legacy else b'Resource File V2.2'
    data[:len(magic)] = magic
    previous = None
    for files, flags in blocks:
        payload = b''
        entries = b''
        for name, content in files.items():
            stored = content if flags & 4 else pack(content, flags)
            offset = len(payload) if flags & 4 else len(data) + len(payload)
            entries += name.encode('utf-16le').ljust(520, b'\0') + b''.join(integer(n) for n in (offset, len(stored), len(content), 0, 0))
            payload += stored
        if flags & 4:
            raw_size = len(payload)
            payload = pack(payload, flags)
            trailer = integer(len(payload)) + integer(raw_size)
        else:
            trailer = b''
        packed_dir = pack(entries, flags)
        offset = len(data) + len(payload) + len(packed_dir) + len(trailer)
        link = header_size - width if previous is None else previous + 8 + width * 2
        data[link:link+width] = integer(offset)
        block = struct.pack('<II', flags, len(files)) + integer(len(packed_dir)) + integer(len(entries)) + integer((1 << (width*8)) - 1)
        data.extend(payload + packed_dir + trailer + block)
        previous = offset
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def file_database(path, archives, files, hashed=False):
    """Modern FileDB framing, with the distinct tag IDs used by 1800 and 117."""
    structures = ({'ArchiveMap': 2, 'FileMap': 3, 'FileTree': 4, 'PathMap': 5,
                   'ArchiveFiles': 6, 'ResidentBuffers': 7} if hashed else
                  {'ArchiveMap': 2, 'FileTree': 3, 'PathMap': 4, 'FileMap': 5,
                   'ArchiveFiles': 6, 'ResidentBuffers': 7})
    attributes = {'FileName': 0x8001, 'ArchiveFileIndex': 0x8002,
                  'Flags': 0x8007 if hashed else 0x8003, 'Buffer': 0x800b}
    data = bytearray()

    def start(tag):
        data.extend(struct.pack('<II', 0, structures[tag] if isinstance(tag, str) else tag))

    def end():
        data.extend(struct.pack('<II', 0, 0))

    def attribute(tag, value):
        tag = attributes[tag] if isinstance(tag, str) else tag
        data.extend(struct.pack('<II', len(value), tag))
        data.extend(value)
        data.extend(bytes(-len(value) % 8))

    def text(value):
        return value.encode('utf-16le')

    start('ArchiveMap')
    if not hashed:
        start('FileTree')
    start('FileMap')
    for name, (archive_index, flags) in files.items():
        attribute(0x8000, struct.pack('<Q', 123) if hashed else text(name))
        start(1)
        attribute('FileName', text(name))
        if archive_index:
            attribute('ArchiveFileIndex', struct.pack('<I', archive_index))
        if flags:
            attribute('Flags', struct.pack('<I', flags))
        end()
    end()
    if not hashed:
        end()
    start('ArchiveFiles')
    start(1)
    for name in archives:
        attribute(0x8000, text(name))
        attribute(0x8000, b'\0')
    end()
    end()
    # Unknown/large attributes must be skipped rather than decoded as file paths.
    start('ResidentBuffers')
    attribute('Buffer', bytes(70000))
    end()
    end()

    def table(entries):
        offset = len(data)
        data.extend(struct.pack('<I', len(entries)))
        data.extend(b''.join(struct.pack('<H', ident) for ident in entries.values()))
        data.extend(b''.join(name.encode() + b'\0' for name in entries))
        return offset

    tags_offset = table(structures)
    attributes_offset = table(attributes)
    data.extend(struct.pack('<IIIIII', 0, 0, tags_offset, attributes_offset, 8, 0xfffffffd))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
