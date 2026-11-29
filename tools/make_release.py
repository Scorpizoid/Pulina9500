# make_release.py - packs a Pulina9500 release into ..\release\:
#   Pulina9500-<version>-src.zip   the source, buildable as it is (BearSSL 0.6's inc\ and
#                                  src\ go in, where PulinaTls.mmp looks for them)
#   Pulina9500-<version>.zip       Pulina.sis + readme.txt + LICENSE.txt + NOTICE.txt +
#                                  BEARSSL.TXT
# Pulina.sis itself is built on the VM (makesis Pulina.pkg, see readme.txt); copy it into
# release\ first, or only the source zip is made. Left out: the Twemoji PNGs
# (emoji.dat, made from them, goes in), the BearSSL tarball, its tests and tools, and
# anything built (.o, .a, .exe, .sis).
#
#   py tools/make_release.py [version]      (default 1.0)
#   py tools/make_release.py --list         only print what would go in

import os, sys, zipfile

listonly = '--list' in sys.argv
args = [a for a in sys.argv[1:] if a != '--list']
version = args[0] if args else '1.0'
root = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))
out = os.path.join(root, 'release')

LICENCES = ['readme.txt', 'LICENSE.txt', 'NOTICE.txt', 'BEARSSL.TXT']
TREES = ['epocc', 'tests', 'tools']
BEARSSL = os.path.join('tools', 'dl', 'bearssl', 'bearssl-0.6')
BEARSSL_KEEP = ['LICENSE.txt', 'README.txt', 'inc', 'src']
SKIP_DIRS = {'__pycache__', 'out', 'obj', 'release', 'dl'}
SKIP_EXT = {'.pyc', '.sis', '.exe', '.o', '.a', '.obj', '.zip', '.log', '.json', '.ini'}


def wanted(name):
    return os.path.splitext(name)[1].lower() not in SKIP_EXT


def walk(top):
    found = []
    for d, dirs, files in os.walk(os.path.join(root, top)):
        dirs[:] = sorted(x for x in dirs if x not in SKIP_DIRS)
        for f in sorted(files):
            if wanted(f):
                found.append(os.path.join(d, f))
    return found


paths = []
for f in sorted(os.listdir(root)):
    p = os.path.join(root, f)
    if os.path.isfile(p) and wanted(f):
        paths.append(p)
for t in TREES:
    paths += walk(t)
for b in BEARSSL_KEEP:
    p = os.path.join(root, BEARSSL, b)
    if os.path.isdir(p):
        for d, dirs, files in os.walk(p):
            dirs.sort()
            paths += [os.path.join(d, f) for f in sorted(files)]
    else:
        paths.append(p)
members = [(p, os.path.relpath(p, root).replace(os.sep, '/')) for p in paths]

if listonly:
    for p, arc in members:
        print(arc, os.path.getsize(p) if os.path.exists(p) else 'MISSING')
    sys.exit(0)

# no release without the licences, and no source zip that can't build PulinaTls.exe
for f in LICENCES:
    if not os.path.exists(os.path.join(root, f)):
        sys.exit('%s is missing: the release must carry it' % f)
for p, arc in members:
    if not os.path.exists(p):
        sys.exit('%s is missing' % arc)
with open(os.path.join(root, 'PulinaTls.mmp')) as mmp:
    srcpath, need = '.', []
    for line in mmp:
        w = line.split()
        if len(w) == 2 and w[0] == 'SOURCEPATH':
            srcpath = w[1].replace('\\', '/')
        elif len(w) == 2 and w[0] == 'SOURCE':
            need.append(os.path.normpath(srcpath + '/' + w[1]).replace(os.sep, '/'))
have = set(arc for p, arc in members)
lost = [n for n in need if n not in have]
if lost:
    sys.exit('PulinaTls.mmp needs files the zip would not carry: %s' % ', '.join(lost))

os.makedirs(out, exist_ok=True)
name = 'Pulina9500-%s-src' % version
zpath = os.path.join(out, name + '.zip')
with zipfile.ZipFile(zpath, 'w', zipfile.ZIP_DEFLATED) as z:
    for p, arc in members:
        z.write(p, name + '/' + arc)
print('%s: %d files, %d KB' % (zpath, len(members), os.path.getsize(zpath) // 1024))

# makesis names it after the .pkg, in whatever case
sis = [f for f in os.listdir(out) if f.lower() == 'pulina.sis']
if not sis:
    print('No Pulina.sis in %s yet: build it on the VM, copy it there and run this again.' % out)
    sys.exit(1)
sis = os.path.join(out, sis[0])
bname = 'Pulina9500-%s' % version
bpath = os.path.join(out, bname + '.zip')
with zipfile.ZipFile(bpath, 'w', zipfile.ZIP_DEFLATED) as z:
    z.write(sis, bname + '/Pulina.sis')
    for f in LICENCES:
        z.write(os.path.join(root, f), bname + '/' + f)
print('%s: Pulina.sis (%d KB) + %s, %d KB' % (bpath, os.path.getsize(sis) // 1024,
                                             ', '.join(LICENCES), os.path.getsize(bpath) // 1024))
