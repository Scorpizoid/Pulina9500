"""Writes the BearSSL files the 9500 build needs into PulinaTls.mmp, between the
"// BearSSL begin" and "// BearSSL end" lines: one SOURCEPATH per folder.

    python tools/make_mmp.py          (after sh tools/bearssl_files.sh)

Also checks that no two sources share a file name: the build puts every object in
one folder.
"""

import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BEAR = r'tools\dl\bearssl\bearssl-0.6\src'


def main():
    used = [l.strip() for l in open(os.path.join(ROOT, 'tools', 'bearssl_used.txt')) if l.strip()]
    by_dir = {}
    for path in used:
        d, f = path.split('/')
        by_dir.setdefault(d, []).append(f)
    lines = []
    for d in sorted(by_dir):
        lines.append('SOURCEPATH    %s\\%s' % (BEAR, d))
        for f in sorted(by_dir[d]):
            lines.append('SOURCE        %s' % f)
    mmp_path = os.path.join(ROOT, 'PulinaTls.mmp')
    mmp = open(mmp_path, encoding='ascii').read()
    begin = mmp.index('// BearSSL begin\n') + len('// BearSSL begin\n')
    end = mmp.index('// BearSSL end')
    mmp = mmp[:begin] + '\n'.join(lines) + '\n' + mmp[end:]

    names = [os.path.splitext(f)[0].lower() for fs in by_dir.values() for f in fs]
    own =[l.split()[1] for l in mmp[:begin].splitlines() if l.split()[:1] == ['SOURCE']]
    names += [os.path.splitext(f)[0].lower() for f in own]
    dups = sorted({n for n in names if names.count(n) > 1})
    if dups:
        sys.exit('two sources with the same name: ' + ', '.join(dups))
    with open(mmp_path, 'w', encoding='ascii', newline='\r\n') as f:
        f.write(mmp)
    print('%s: %d BearSSL files in %d folders, %d sources in all' % (mmp_path, len(used), len(by_dir), len(names)))


if __name__ == '__main__':
    main()
