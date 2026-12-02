"""python tools/census.py: what the games' logs kept on this PC (build/eden-runs) say the port lacks, by how many games say it"""
import collections, glob, os, re
BS = chr(92)
functions, values, others = (collections.defaultdict(set) for _ in range(3))
for f in glob.glob('build/eden-runs/*/*.txt'):
    if os.path.basename(f) not in ('log.txt', 'log.prev.txt', 'crash.txt'): continue
    t = open(f, encoding='utf-8', errors='replace').read()
    m = re.search(r'nuplauncher/([^\n(]{3,40})', t)
    n = m.group(1)[:18] if m else f.replace(BS, '/').split('/')[2]
    for x in re.findall(r'\[nvn\] (\w+) is called, which', t): functions[x].add(n)
    for x in re.findall(r'value (\d+): told (\S+) \(not a value', t): values[x].add(n)
    for l in t.split('\n'):
        if len(l) < 260 and re.search(r"beyond|isn.t known|not done|left out|REFUSED|result [1-9a-f]\w+, from|unknown", l):
            others[re.sub(r'0x[0-9a-f]+|\b[0-9a-f]{6,}\b|\d+', 'N', l)[:120]].add(n)
print('== functions of NVN that are answered with nothing')
for k, v in sorted(functions.items(), key=lambda x: -len(x[1])): print(len(v), k, '' if len(v) > 3 else sorted(v))
print('== values asked of the device that were not known')
print({k: len(v) for k, v in sorted(values.items(), key=lambda x: -len(x[1]))})
print('== others')
for k, v in sorted(others.items(), key=lambda x: -len(x[1]))[:60]: print(len(v), k)
