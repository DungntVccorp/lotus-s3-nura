#!/usr/bin/env python3
"""List initcalls in the order do_one_initcall() runs them (1-based, as painted by
the Lotus fb-marker patch). Usage: decode_initcalls.py <Image> <System.map> > initcalls.txt"""
import bisect, struct, sys
img = open(sys.argv[1], 'rb').read()
syms = {}
funcs = []
for line in open(sys.argv[2]):
    a, t, n = line.split()[:3]
    a = int(a, 16)
    syms[n] = a
    if t in 'tTwW':
        funcs.append((a, n))
funcs.sort()
addrs = [a for a, _ in funcs]
text = syms['_text']
start, end = syms['__initcall_start'], syms['__initcall_end']
levels = {syms['__initcall%d_start' % i]: i for i in range(8)}
n = 0
lvl = 'early'
for ent in range(start, end, 4):
    if ent in levels:
        lvl = levels[ent]
    off = struct.unpack_from('<i', img, ent - text)[0]
    fn = ent + off
    i = bisect.bisect_right(addrs, fn) - 1
    n += 1
    print('%4d  level=%-5s %s' % (n, lvl, funcs[i][1] if funcs[i][0] == fn else '?%x' % fn))
