"""Writes ps2_vita_install_font.h, the letters of the Vita's installer: make_install_font.py <DejaVuSans.ttf> <DejaVuSans-Bold.ttf> <out>"""
import sys
from PIL import Image, ImageDraw, ImageFont


def font(path, size, name, letters=None):
    face = ImageFont.truetype(path, size)
    up, down = face.getmetrics()
    height, widths, offsets, values = up + down, [], [], []
    for code in range(32, 127):
        c = chr(code)
        width = round(face.getlength(c)) if letters is None or c in letters else 0
        offsets.append(len(values))
        widths.append(width)
        if width:
            image = Image.new('L', (width, height))
            ImageDraw.Draw(image).text((0, 0), c, font=face, fill=255)
            values += [round(v / 17) for v in image.tobytes()]
    values += [0] * (len(values) % 2)
    data = [values[i] | values[i + 1] << 4 for i in range(0, len(values), 2)]

    def rows(numbers):
        return ''.join('        ' + ', '.join(map(str, numbers[i:i + 40])) + ',\n' for i in range(0, len(numbers), 40))
    return (f'    inline constexpr unsigned char {name}Widths[95] = {{\n{rows(widths)}    }};\n'
            f'    inline constexpr unsigned int {name}Offsets[95] = {{\n{rows(offsets)}    }};\n'
            f'    inline constexpr unsigned char {name}Pixels[] = {{\n{rows(data)}    }};\n'
            f'    inline constexpr Font {name}Font{{{height}, {name}Widths, {name}Offsets, {name}Pixels}};\n')


text, bold, out = sys.argv[1:]
with open(out, 'w', encoding='ascii', newline='\n') as file:
    file.write('// Made by tools/make_install_font.py from DejaVu Sans (free license, dejavu-fonts.github.io). 4 bits of coverage per pixel.\n#pragma once\n\n'
               'namespace ps2x_vita_install\n{\n    struct Font\n    {\n        int height;\n        const unsigned char *widths;\n'
               '        const unsigned int *offsets;\n        const unsigned char *pixels;\n    };\n')
    file.write(font(text, 24, 'kText') + font(bold, 44, 'kTitle', set('Persona 3 FES')) + '}\n')
