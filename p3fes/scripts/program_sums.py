"""Checksums of the original program's functions, for ps2_disc_code.cpp: program_sums.py <SLUS_216.21> <p3fes_map.csv> <out.inc>"""
import csv, struct, sys

program = open(sys.argv[1], 'rb').read()
header, = struct.unpack_from('<I', program, 28)
_, offset, base, _, size = struct.unpack_from('<5I', program, header)
with open(sys.argv[3], 'w', newline='\n') as out:
    for row in sorted(list(csv.reader(open(sys.argv[2])))[1:], key=lambda r: int(r[1], 16)):
        begin, length = int(row[1], 16), int(row[3]) & ~3
        if not length or begin + length > base + size:
            continue
        total = 0x811C9DC5
        for word, in struct.iter_unpack('<I', program[offset + begin - base:offset + begin - base + length]):
            total = (total ^ word) * 0x01000193 & 0xFFFFFFFF
            total ^= total >> 15
        out.write(f'{{0x{begin:X}u,{length}u,0x{total:08X}u}},\n')
