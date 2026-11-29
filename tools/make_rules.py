"""Makes rules.txt, the #pulina rules the welcome screen shows, from pulina-app's
ui/brand.js (BRAND.rules, which comes from https://www.pulina.fi/saannot/).

    python tools/make_rules.py path/to/brand.js

rules.txt is UTF-8, one paragraph per line:
    # heading        - rule title (the phone numbers them)
    @ link           anything else: body text
"""

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
JS_STR = r"'((?:[^'\\]|\\.)*)'"


def unjs(s):
    return re.sub(r"\\(.)", r"\1", s)


def main():
    src = open(sys.argv[1], encoding='utf-8').read()
    block = src[src.index('rules: {'):src.index('icons:')]
    title = unjs(re.search(r"title:\s*" + JS_STR, block).group(1))
    intro = unjs(re.search(r"intro:\s*" + JS_STR, block).group(1))
    link = unjs(re.search(r"link:\s*" + JS_STR, block).group(1))
    items = re.findall(r"\{\s*title:\s*" + JS_STR + r",\s*body:\s*" + JS_STR + r",?\s*\}", block, re.S)
    out = ['# ' + title, intro]
    for t, b in items:
        out.append('- ' + unjs(t))
        if unjs(b):
            out.append(unjs(b))
    out.append('@ ' + link)
    path = os.path.join(ROOT, 'rules.txt')
    with open(path, 'w', encoding='utf-8', newline='\r\n') as f:
        f.write('\n'.join(out) + '\n')
    print('%s: %d rules' % (path, len(items)))


if __name__ == '__main__':
    main()
