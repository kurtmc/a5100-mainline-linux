#!/usr/bin/env python3
"""Instructions for each picture from a file of callgrind, by library, by function, and with everything that a function calls: play_cost.py FILE PICTURES [LINES]"""
import collections, re, sys

names, own, objects, calls = {}, collections.Counter(), collections.Counter(), collections.Counter()


def name(kind, text):
    m = re.match(r"\((\d+)\)(?: (.*))?", text)
    if m[2]: names[kind, m[1]] = m[2]
    return names[kind, m[1]]


ob = fn = None; skip = False; n = float(sys.argv[2]); lines = int(sys.argv[3]) if len(sys.argv) > 3 else 45
edges = collections.defaultdict(collections.Counter)
for line in open(sys.argv[1]):
    line = line.rstrip("\n")
    if line.startswith("ob="): ob = name("ob", line[3:]).split("/")[-1]
    elif line.startswith("fn="): fn = (ob, name("fn", line[3:]))
    elif line.startswith("cob="): cob = name("ob", line[4:]).split("/")[-1]
    elif line.startswith("cfn="): cfn = name("fn", line[4:])
    elif re.match(r"(fl|fi|fe|cfi|cfl)=", line): name("fl", line.split("=", 1)[1])
    elif line.startswith("calls="): skip = True; calls[cfn] += int(line[6:].split()[0])
    elif re.match(r"[\d+*-]", line):
        v = line.split()
        cost = int(v[1]) if len(v) > 1 else 0
        if skip: edges[fn][cfn] += cost; skip = False
        else: own[fn] += cost; objects[ob] += cost
total = sum(own.values())
print(f"{total / n:10.0f} instructions for each of {n:.0f} pictures")
for o, c in objects.most_common(8): print(f"{c / n:10.0f} {100 * c / total:5.1f}%  {o}")
print()
for f, c in own.most_common(lines): print(f"{c / n:10.0f} {100 * c / total:5.1f}%  {calls[f[1]] / n:8.1f} calls  {f[1]}")
deep = collections.Counter({f[1]: own[f] + sum(edges[f].values()) for f in own})
print("\nwith what they call")
for f, c in deep.most_common(lines): print(f"{c / n:10.0f} {100 * c / total:5.1f}%  {calls[f] / n:8.1f} calls  {f}")
