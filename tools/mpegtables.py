# Reads the variable length code tables of ITU-T H.262's annex B from its text (pdftotext -layout) and
# writes them as C tables: mpegtables.py <H262 text> <out.inc>
import re, sys
text = open(sys.argv[1], encoding='utf-8', errors='replace').read().replace('\u2013', '-').split('\n')

def section(title, stop):
    start = max(i for i, l in enumerate(text) if l.rstrip().endswith(title) and l.strip().startswith('Table B.'))
    out = []
    for l in text[start + 1:]:
        if re.search(stop, l): break
        out.append(l)
    return out

def bits(code):
    code = code.replace(' ', '')
    return int(code, 2), len(code)

def pairs(title, stop, value=r'-?\d+'):
    found = []
    for l in section(title, stop):
        for m in re.finditer(r'(?<![\d\w])((?:[01]+ )*[01]+)\s{2,}(' + value + r')(?=\s|$)', l):
            found.append((bits(m.group(1)), int(m.group(2))))
    return found

def types(title, stop):
    found = []
    for l in section(title, stop):
        m = re.match(r'\s+((?:[01]+ )*[01]+)\s+([01])\s+([01])\s+([01])\s+([01])\s+([01])\s+([01])\s', l)
        if m:
            quant, forward, backward, pattern, intra = (int(m.group(n)) for n in range(2, 7))
            found.append((bits(m.group(1)), quant | forward << 1 | backward << 2 | pattern << 3 | intra << 4))
    return found

def coefficients():
    found = []
    for part in ('Table B.14 - DCT coefficients Table zero',):
        starts = [i for i, l in enumerate(text) if 'Table B.14 - DCT coefficients Table zero' in l and l.strip().startswith('Table')]
        end = min(i for i, l in enumerate(text) if 'Table B.15 - DCT coefficients Table one' in l and l.strip().startswith('Table'))
        for l in text[starts[0]:end]:
            m = re.match(r'\s*((?:[01]+ )*[01]+) s\s+(?:\(Note \d\))?\s*(\d+)\s+(\d+)\s*$', l)
            if m and not l.strip().startswith('1 s'):   # "1 s" is the first coefficient's form of "11 s"
                found.append((bits(m.group(1)), int(m.group(2)) << 8 | int(m.group(3))))
    return found

out = ['// Made by tools/mpegtables.py from the tables of ITU-T H.262 (07/95), annex B: each row a code, its', '// length in bits and what it stands for.', '']
def table(name, rows, note):
    out.append('// %s (%d codes)' % (note, len(rows)))
    out.append('static const struct MpegCode %s[] = {' % name)
    for n in range(0, len(rows), 6):
        out.append('\t' + ' '.join('{ 0x%x, %d, %d },' % (c, l, v) for (c, l), v in rows[n:n + 6]))
    out.append('};')
    out.append('')
    print(name, len(rows))

nxt = r'Table B\.\d+ '
table('mpegIncrement', pairs('macroblock_address_increment', nxt), 'Table B.1: macroblock_address_increment')
table('mpegTypeI', types('macroblock_type in I-pictures', nxt), 'Table B.2: macroblock_type in I-pictures, as quant 1, forward 2, backward 4, pattern 8, intra 16')
table('mpegTypeP', types('macroblock_type in P-pictures', nxt), 'Table B.3: macroblock_type in P-pictures')
table('mpegTypeB', types('macroblock_type in B-pictures', nxt), 'Table B.4: macroblock_type in B-pictures')
table('mpegPattern', pairs('coded_block_pattern', nxt), 'Table B.9: coded_block_pattern')
table('mpegMotion', pairs('codes for motion_code', nxt), 'Table B.10: motion_code')
table('mpegSizeLuminance', pairs('dct_dc_size_luminance', nxt), 'Table B.12: dct_dc_size_luminance')
table('mpegSizeChrominance', pairs('dct_dc_size_chrominance', nxt), 'Table B.13: dct_dc_size_chrominance')
table('mpegCoefficient', coefficients(), 'Table B.14: DCT coefficients, without the sign bit, as run * 256 + level')
open(sys.argv[2], 'w', newline='\n').write('\n'.join(out))
