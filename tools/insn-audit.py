"""Compare the C++ that two codegen runs emit for each PowerPC instruction type.

usage: insn_audit.py <generated_dir_a> <generated_dir_b> <report.txt>

Each '// mnemonic operands' comment and the lines after it (up to the next comment or label) form one
instruction's code. Registers, numbers and addresses become placeholders and a few pure spellings are
unified, so what remains per mnemonic is the shape of the computation. The report lists every mnemonic
whose set of shapes differs, with examples from both sides, for reading by hand.
"""
import collections, glob, os, re, sys

COMMENT = re.compile(r'^\s*// ([a-z][a-z0-9.]*)\b(.*)$')
LABEL = re.compile(r'^\s*loc_[0-9A-F]+:')

SPELLING = [
    (re.compile(r'\bdouble\('), 'f64('), (re.compile(r'\bfloat\('), 'f32('),
    (re.compile(r'\bstd::sqrt\('), 'sqrt('), (re.compile(r'\bstd::fma\('), 'fma('),
    (re.compile(r'\bstd::abs\('), 'abs('), (re.compile(r'\bstd::fabs\('), 'fabs('),
    (re.compile(r'\buint32_t\b'), 'u32'), (re.compile(r'\bint32_t\b'), 's32'),
    (re.compile(r'\buint64_t\b'), 'u64'), (re.compile(r'\bint64_t\b'), 's64'),
    (re.compile(r'\buint16_t\b'), 'u16'), (re.compile(r'\bint16_t\b'), 's16'),
    (re.compile(r'\buint8_t\b'), 'u8'), (re.compile(r'\bint8_t\b'), 's8'),
    (re.compile(r'\bi(8|16|32|64)\b'), r's\1'),
    (re.compile(r'\.Compare\b'), '.compare'),
    (re.compile(r'static_cast<(\w+)>'), r'\1'),
    (re.compile(r'\bREX_STACK_(LOAD|STORE)_'), r'REX_\1_'),
    (re.compile(r'\b(ctx\.)?fpscr\.[A-Za-z]*FlushMode[A-Za-z]*\(\);'), ''),
]
NORMAL = [
    (re.compile(r'\bctx\.'), ''),                       # ctx.r3 vs a local r3
    (re.compile(r'\b(r|f|v|cr)\d+\b'), r'\1#'),
    (re.compile(r'\bloc_[0-9A-F]+\b'), 'LOC'),
    (re.compile(r'\bsub_[0-9A-F]+\b'), 'SUB'),
    (re.compile(r'\b__\w+_\d+\b'), 'MILLI'),
    (re.compile(r'0x[0-9a-fA-F]+'), 'N'),
    (re.compile(r'(?<![\w#])-?\d+(\.\d+)?(e-?\d+)?[fFuUlL]*\b'), 'N'),
    (re.compile(r'\s+'), ' '),
]

def shape(lines):
    text = ' '.join(l.strip() for l in lines)
    for pat, rep in SPELLING + NORMAL:
        text = pat.sub(rep, text)
    return text.strip()

def collect(folder):
    shapes = collections.defaultdict(collections.Counter)
    example = {}
    files = sorted(glob.glob(os.path.join(folder, '*_recomp.*.cpp')))
    if not files:
        sys.exit(f'no *_recomp.*.cpp in {folder}')
    for path in files:
        mnem, operands, body = None, '', []
        def flush():
            if mnem:
                s = shape(body)
                shapes[mnem][s] += 1
                example.setdefault((mnem, s), f'{mnem}{operands}  ->  ' + ' | '.join(l.strip() for l in body))
        with open(path, encoding='utf-8', errors='replace') as fh:
            for line in fh:
                m = COMMENT.match(line)
                if m or LABEL.match(line) or line.startswith('}') or line.startswith('REX_FUNC') or line.startswith('PPC_FUNC'):
                    flush()
                    mnem, operands, body = (m.group(1), m.group(2), []) if m else (None, '', [])
                    continue
                if mnem is not None and line.strip():
                    body.append(line.rstrip('\n'))
            flush()
    return shapes, example

def main():
    a_dir, b_dir, out = sys.argv[1:4]
    a, ea = collect(a_dir)
    b, eb = collect(b_dir)
    same, differ, only = [], [], []
    for mnem in sorted(set(a) | set(b)):
        if mnem not in a or mnem not in b:
            only.append(mnem); continue
        (same if set(a[mnem]) == set(b[mnem]) else differ).append(mnem)
    with open(out, 'w', encoding='utf-8') as fh:
        fh.write(f'A={a_dir}\nB={b_dir}\n')
        fh.write(f'mnemonics: {len(set(a) | set(b))}, same shapes: {len(same)}, differ: {len(differ)}, one side only: {len(only)}\n\n')
        for mnem in only:
            side = 'A' if mnem in a else 'B'
            fh.write(f'== {mnem}: only in {side} ({sum((a if side == "A" else b)[mnem].values())} uses)\n')
        for mnem in differ:
            fh.write(f'\n== {mnem}: A {sum(a[mnem].values())} uses / {len(a[mnem])} shapes, B {sum(b[mnem].values())} uses / {len(b[mnem])} shapes\n')
            for s, n in a[mnem].most_common():
                if s not in b[mnem]:
                    fh.write(f'  A only x{n}: {ea[(mnem, s)][:400]}\n')
            for s, n in b[mnem].most_common():
                if s not in a[mnem]:
                    fh.write(f'  B only x{n}: {eb[(mnem, s)][:400]}\n')
    print(f'same {len(same)}, differ {len(differ)}, one side only {len(only)} -> {out}')

main()
