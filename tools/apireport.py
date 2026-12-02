"""python tools/apireport.py <run folder>                what a game's API report (the launcher's setting) says, as a list of what to look at
python tools/apireport.py <run folder> calls [words]  every function it calls, how often and with what
python tools/apireport.py <run folder> last [n]       the last n calls in order (200)
python tools/apireport.py <run folder> picture <n>    what one picture was made of, counted
python tools/apireport.py <run folder> ipc <number>   the bytes of a service's request and answer
"""
import collections, os, struct, sys

OTHER = 0x1FFFFF
SVC = {1: 'SetHeapSize', 2: 'SetMemoryPermission', 3: 'SetMemoryAttribute', 4: 'MapMemory', 5: 'UnmapMemory', 6: 'QueryMemory', 7: 'ExitProcess', 8: 'CreateThread', 9: 'StartThread', 0xA: 'ExitThread', 0xB: 'SleepThread',
       0xC: 'GetThreadPriority', 0xD: 'SetThreadPriority', 0xE: 'GetThreadCoreMask', 0xF: 'SetThreadCoreMask', 0x10: 'GetCurrentProcessorNumber', 0x11: 'SignalEvent', 0x12: 'ClearEvent', 0x13: 'MapSharedMemory',
       0x14: 'UnmapSharedMemory', 0x15: 'CreateTransferMemory', 0x16: 'CloseHandle', 0x17: 'ResetSignal', 0x18: 'WaitSynchronization', 0x19: 'CancelSynchronization', 0x1A: 'ArbitrateLock', 0x1B: 'ArbitrateUnlock',
       0x1C: 'WaitProcessWideKeyAtomic', 0x1D: 'SignalProcessWideKey', 0x1E: 'GetSystemTick', 0x1F: 'ConnectToNamedPort', 0x21: 'SendSyncRequest', 0x22: 'SendSyncRequestWithUserBuffer', 0x24: 'GetProcessId',
       0x25: 'GetThreadId', 0x26: 'Break', 0x27: 'OutputDebugString', 0x28: 'ReturnFromException', 0x29: 'GetInfo', 0x2A: 'FlushEntireDataCache', 0x2B: 'FlushDataCache', 0x2C: 'MapPhysicalMemory', 0x2D: 'UnmapPhysicalMemory',
       0x30: 'GetResourceLimitLimitValue', 0x32: 'SetThreadActivity', 0x33: 'GetThreadContext3', 0x34: 'WaitForAddress', 0x35: 'SignalToAddress'}


def load(folder):
    R = {'absent': [], 'call': {}, 'svc': [], 'ipc': [], 'head': {}, 'whole': False}
    for line in open(os.path.join(folder, 'api-report.txt'), encoding='utf-8', errors='replace'):
        p = line.rstrip('\n').split('\t')
        if p[0] == 'absent': R['absent'].append((p[1], int(p[2])))
        elif p[0] == 'call':
            combos = []
            for c in p[7].split():
                a, n = c.split(':')
                a = int(a, 16)
                combos.append((int(n), tuple(a >> s & OTHER for s in (42, 21, 0))))
            R['call'][int(p[1])] = dict(name=p[2], module=p[3], n=int(p[4]), last=p[5], more=int(p[6]), combos=sorted(combos, reverse=True))
        elif p[0] == 'svc': R['svc'].append((int(p[1], 16), int(p[2])))
        elif p[0] == 'ipc': R['ipc'].append(dict(at=int(p[1]), name=p[2], type=int(p[3]), cmd=int(p[4]), n=int(p[5]), failed=int(p[6]), rc=p[7], result=int(p[8], 16), slowest=int(p[9])))
        elif p[0] == 'end': R['whole'] = True
        else: R['head'][p[0]] = p[1:]
    return R


def trace(folder):
    d = open(os.path.join(folder, 'api-trace.bin'), 'rb').read()
    magic, done, room, size = struct.unpack_from('<4Q', d)
    if magic != 0x3145434152544150: raise SystemExit('api-trace.bin has no head: nothing was recorded')
    first = max(0, done - room)
    # (what was being written when the game ended may be newer than its neighbours: the order is by time)
    out = []
    for k in range(first, done):
        tick, what, thread, a, b, c, e = struct.unpack_from('<QII4Q', d, 512 + (k % room) * size)
        if tick: out.append((tick, what, thread, (a, b, c, e)))
    out.sort(key=lambda r: r[0])
    return out


def arg(v): return '*' if v == OTHER else str(v)
def code(v): return '%x (2%03d-%04d)' % (v, v & 0x1FF, v >> 9 & 0x1FFF) if v else '0'


def said(R, r):
    tick, what, thread, a = r
    if what >> 16 == 1: return 'svc %s(%s)' % (SVC.get(what & 0xFFFF, hex(what & 0xFFFF)), ', '.join('%x' % v for v in a))
    if what >> 16 == 2: return 'ipc %s command %d (type %d): %s, result %s, %d us' % (struct.pack('<Q', a[0]).rstrip(b'\0').decode('latin1'), struct.unpack('<i', struct.pack('<I', a[1] >> 32))[0], a[1] & 0xFFFFFFFF, '%x' % (a[2] >> 32), code(a[2] & 0xFFFFFFFF), a[3])
    if what >> 16 == 3: return '---- picture %d' % a[0]
    c = R['call'].get(what)
    return '%s(%s)' % (c['name'] if c else 'call %d' % what, ', '.join('%x' % v for v in a))


def summary(R, folder):
    absent = {n for n, _ in R['absent']}
    print('pictures', R['head'].get('pictures', ['?'])[0], '; calls recorded', *R['head'].get('records', ['?']), '' if R['whole'] else '; THE REPORT IS CUT SHORT')
    print('\n== missing: NVN functions the game asks for that this port answers with 0, and how often they are called')
    for n, k in sorted(R['absent'], key=lambda x: -x[1]):
        c = next((c for c in R['call'].values() if c['name'] == n), None)
        print('  %8d  %s%s' % (k, n, '   with ' + '; '.join('%s: %d' % (','.join(map(arg, a)), m) for m, a in c['combos'][:4]) if c and k else ''))
    print('\n== failed: requests to services that were answered with an error')
    for s in sorted(R['ipc'], key=lambda s: -s['failed']):
        if s['failed']: print('  %6d of %6d  %s command %d (type %d): kernel %s, result %s   [ipc %d]' % (s['failed'], s['n'], s['name'], s['cmd'], s['type'], s['rc'], code(s['result']), s['at']))
    print('\n== slow: requests that took 20 ms or more at their slowest')
    for s in sorted(R['ipc'], key=lambda s: -s['slowest']):
        if s['slowest'] >= 20000: print('  %8d us  %s command %d, %d times' % (s['slowest'], s['name'], s['cmd'], s['n']))
    print('\n== graphics calls used (NVN), the most called first')
    for c in sorted((c for c in R['call'].values() if c['name'].startswith('nvn') and c['n']), key=lambda c: -c['n'])[:60]:
        print('  %9d  %s%s  %s%s' % (c['n'], c['name'], ' (MISSING)' if c['name'] in absent else '', '; '.join('%s: %d' % (','.join(map(arg, a)), m) for m, a in c['combos'][:3]), ' ...' if c['more'] else ''))
    print('\n== graphics settings that are only numbers: each one the game uses')
    for c in sorted((c for c in R['call'].values() if c['name'].startswith('nvn') and c['n'] and any(w in c['name'] for w in ('Format', 'SetFlags', 'SetTarget', 'Func', 'Mode', 'Barrier', 'Filter', 'SetSamples', 'Equation', 'SetPresentInterval'))), key=lambda c: c['name']):
        print('  %s: %s%s' % (c['name'], '; '.join('%s: %d' % (','.join(map(arg, a)), m) for m, a in sorted(c['combos'], key=lambda x: x[1])), ' and more' if c['more'] else ''))
    print('\n== the SDK\'s functions, the most called first')
    for c in sorted((c for c in R['call'].values() if not c['name'].startswith('nvn') and c['n']), key=lambda c: -c['n'])[:40]: print('  %9d  %s (%s)' % (c['n'], c['name'], c['module']))
    print('\n== system calls')
    for k, n in sorted(R['svc'], key=lambda x: -x[1]): print('  %9d  %s' % (n, SVC.get(k, hex(k))))
    print('\n%d functions are taken from others and %d of them were called; %d kinds of requests to services' % (len(R['call']), sum(1 for c in R['call'].values() if c['n']), len(R['ipc'])))


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    if len(sys.argv) < 2: raise SystemExit(__doc__)
    folder, what = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else ''
    R = load(folder)
    if not what: summary(R, folder)
    elif what == 'calls':
        words = [w.lower() for w in sys.argv[3:]]
        for k, c in sorted(R['call'].items(), key=lambda x: -x[1]['n']):
            if all(w in c['name'].lower() for w in words): print('%9d  %s (%s)  %s' % (c['n'], c['name'], c['module'], '; '.join('%s: %d' % (','.join(map(arg, a)), m) for m, a in c['combos'][:24])))
    elif what == 'last':
        T = trace(folder)
        for r in T[-int(sys.argv[3] if len(sys.argv) > 3 else 200):]: print('%12.3f ms  thread %x  %s' % ((r[0] - T[-1][0]) / (float(R['head']['records'][4]) / 1000), r[2] & 0xFFFF, said(R, r)))
    elif what == 'picture':
        n, at = int(sys.argv[3]), None
        count = collections.Counter()
        for r in trace(folder):
            if r[1] >> 16 == 3: at = r[3][0]
            elif at == n - 1: count[R['call'][r[1]]['name'] if r[1] in R['call'] else 'svc ' + SVC.get(r[1] & 0xFFFF, '?') if r[1] >> 16 == 1 else 'ipc'] += 1
        for k, m in count.most_common(): print('%8d  %s' % (m, k))
        if not count: print('that picture is not in what was kept')
    elif what == 'ipc':
        d = open(os.path.join(folder, 'api-ipc.bin'), 'rb').read()
        for o in range(0, len(d) - 515, 516):
            if struct.unpack_from('<I', d, o)[0] != int(sys.argv[3]): continue
            for name, b in (('asked', d[o + 4:o + 260]), ('answered', d[o + 260:o + 516])):
                print(name)
                for x in range(0, 256, 16): print('  %02x  %s  %s' % (x, b[x:x + 16].hex(' '), ''.join(chr(v) if 32 <= v < 127 else '.' for v in b[x:x + 16])))
    else: raise SystemExit(__doc__)


if __name__ == '__main__': main()
