"""aw-nr Fase 5 C1-C3 from an aw-nr-4 capture (awcapN.txt): passes, EDRAM reuse, resolve -> readers."""
import re, sys
CFMT = {0:'8888',1:'8888g',2:'2_10_10_10',3:'7e3',4:'16_16',5:'16x4',6:'16_16f',7:'fp16x4',0xA:'2101010as',0xC:'7e3as16',0xE:'32f',0xF:'32_32f'}
TFMT = {6:'8888',7:'2_10_10_10',18:'dxt1',19:'dxt3',20:'dxt5',22:'24_8',23:'24_8f',25:'16_16',26:'16x4',28:'16_16x',29:'16x4x',30:'16f',31:'16_16f',32:'fp16x4',36:'32f',37:'32_32f'}
def kv(line):
    return dict(re.findall(r'(\w+)=([^\s]+)', line))
events = []
for line in open(sys.argv[1], errors='replace'):
    if line.startswith('D '):
        d = kv(line); d['n'] = int(line.split()[1]); d['tex'] = []; events.append(('D', d))
    elif line.startswith('  T') and events and events[-1][0] == 'D':
        p = line.split(); words = [int(x, 16) for x in p[1:7]]
        base = int(re.search(r'base=([0-9A-F]+)', line).group(1), 16)
        events[-1][1]['tex'].append((int(p[0][1:]), words, base))
    elif line.startswith('R '):
        events.append(('R', kv(line)))
h = lambda x: int(x, 16)
# C1/C2: passes = runs of draws with the same render target setup
passes, cur = [], None
for kind, e in events:
    if kind == 'D':
        key = (e['surf'], e['c0'], e['dep'], e['mc'])
        if not cur or cur['key'] != key:
            cur = {'key': key, 'draws': [], 'res': []}; passes.append(cur)
        cur['draws'].append(e)
    elif cur:
        cur['res'].append(e)
print('# pass | draws | pitch msaa | color(base,fmt) | depth(base,fmt) | mode | first-draw blend/dc | resolves')
edram_owner = {}  # tile base -> (what, pass index)
for i, p in enumerate(passes):
    surf, c0, dep, mc = (h(x) for x in p['key'])
    pitch, msaa = surf & 0x3FFF, (surf >> 16) & 3
    cbase, cfmt = c0 & 0xFFF, (c0 >> 16) & 0xF
    dbase, dfmt = dep & 0xFFF, (dep >> 16) & 1
    color = (mc & 7) != 5
    d0 = p['draws'][0]
    bl0, dc = h(d0['bl0']), h(d0['dc'])
    blend = bl0 != 0x00010001
    ztest, zwrite = bool(dc & 2), bool(dc & 4)
    notes = []
    for what, base, fmtname, reads in ((('C', cbase, CFMT.get(cfmt, cfmt), blend),) if color else ()) + (('Z', dbase, 'D24FS8' if dfmt else 'D24S8', ztest),):
        prev = edram_owner.get(base)
        if prev and prev[0] != (what, fmtname, pitch):
            notes.append(f"{what}@{base:03X} was {prev[0][0]}:{prev[0][1]}/p{prev[0][2]} (pass {prev[1]}) -> {'NEEDS old data' if reads else 'overwrite'}")
        edram_owner[base] = ((what, fmtname, pitch), i)
    res = []
    for r in p['res']:
        cc = h(r['copyctl']); src = cc & 7
        clr = ('+clrC' if cc & 0x100 else '') + ('+clrZ' if cc & 0x200 else '')
        res.append(f"{r['addr']}{'(Z)' if src == 4 else ''}{clr}")
        if cc & 0x100: edram_owner.pop(cbase, None)
        if cc & 0x200: edram_owner.pop(dbase, None)
    print(f"{i:3d} | {len(p['draws']):4d} | {pitch:4d} x{1<<msaa} | " + (f"{cbase:03X} {CFMT.get(cfmt,cfmt):9s}" if color else 'depth-only   ') +
          f" | {dbase:03X} {'D24FS8' if dfmt else 'D24S8'} | {mc&7} | bl={bl0:08X} z={'T' if ztest else '-'}{'W' if zwrite else '-'} | {' '.join(res)}")
    for n in notes: print('      ! ' + n)
# C3: resolve -> readers
print('\n# resolve -> readers (texture fetches of the same base until the next resolve to it)')
last = {}
readers = {}
seq = 0
for kind, e in events:
    if kind == 'R':
        seq += 1; a = h(e['addr']); last[a] = seq; readers[(a, seq)] = {'r': e, 'rd': []}
    else:
        for idx, w, base in e['tex']:
            if base in last:
                fmt = w[1] & 0x3F; signs = (w[0] >> 2) & 0xFF; clamp = (w[0] >> 10) & 7
                expadj = (w[3] >> 13) & 0x3F
                readers[(base, last[base])]['rd'].append(f"D{e['n']} ps={e['ps'][:8]} tf{idx} {TFMT.get(fmt,fmt)} s{signs:02X} c{clamp} e{expadj}")
for (a, s), v in sorted(readers.items(), key=lambda x: x[0][1]):
    r = v['r']; dinfo = h(r['dinfo']); dfmt = (dinfo >> 7) & 0x3F
    rd = v['rd']
    uniq = sorted(set(x.split(' ', 2)[2] if ' ' in x else x for x in rd))
    print(f"R{s:3d} {a:08X} dest={TFMT.get(dfmt,dfmt)} src={'Z' if (h(r['copyctl'])&7)==4 else 'C'} readers={len(rd)} {'; '.join(uniq)[:150]}")
