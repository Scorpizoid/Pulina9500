"""Makes Pulina's emoji table (emoji_tab.h) and, given pictures, emoji.dat.

    python tools/make_emoji.py                     emoji_tab.h only
    python tools/make_emoji.py --png DIR [--size 13]   also emoji.dat from Twemoji PNGs

The list holds every emoji #pulina used in 20,000 lines (25.10.-14.11.2026), the
targets of Pulina's emoticons (lib.js EMOTICONS) and its quick reactions, plus the
common ones around them. Index 0 is "an emoji we have no picture of". Indexes 1-10
are the reaction palette, Pulina's QUICK_REACTIONS first.

DIR holds PNGs named like Twemoji's: lower-case hex code points joined by "-",
without FE0F (1f602.png, 2764.png, 1f1eb-1f1ee.png). Twemoji graphics are by Twitter,
CC-BY 4.0 (https://github.com/jdecked/twemoji).

emoji.dat: "PEMO", version 1, size (pixels), count (u16 LE), then count pictures of
size*size RGBA, row by row. The phone blends them onto its own background colours.
Needs Pillow for --png.
"""

import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def flag(cc):
    """A two-letter flag as one pseudo code point: 0x110000 + 26*a + b."""
    return 0x110000 + 26 * (ord(cc[0]) - 65) + (ord(cc[1]) - 65)


# (code point, sent with FE0F, text without a picture). Order = index, from 1.
EMOJI = [
    # The reaction palette
    (0x1F44D, 0, '(y)'), (0x1F602, 0, ":'D"), (0x2764, 1, '<3'), (0x1F525, 0, '(tuli)'),
    (0x1F62E, 0, ':O'), (0x1F601, 0, ':D'), (0x1F642, 0, ':)'), (0x1F641, 0, ':('),
    (0x1F622, 0, ":'("), (0x1F914, 0, '(hmm)'),
    # Faces
    (0x1F600, 0, ':D'), (0x1F923, 0, 'xD'), (0x1F603, 0, ':D'), (0x1F604, 0, ':D'),
    (0x1F605, 0, "^^'"), (0x1F606, 0, 'xD'), (0x1F609, 0, ';)'), (0x1F60A, 0, '^^'),
    (0x1F643, 0, '(:'), (0x1F60D, 0, '<3'), (0x1F970, 0, '<3'), (0x1F618, 0, ':*'),
    (0x1F61B, 0, ':P'), (0x1F61C, 0, ';P'), (0x1F92A, 0, ':P'), (0x1F610, 0, ':|'),
    (0x1F611, 0, '-_-'), (0x1F928, 0, 'o_O'), (0x1F644, 0, '-.-'), (0x1F60F, 0, ':>'),
    (0x1F612, 0, ':/'), (0x1F615, 0, ':/'), (0x2639, 1, ':('), (0x1F61E, 0, ':('),
    (0x1F62D, 0, ';_;'), (0x1F62F, 0, ':o'), (0x1F632, 0, ':O'), (0x1F633, 0, ':$'),
    (0x1F631, 0, 'D:'), (0x1F627, 0, 'D:'), (0x1F616, 0, ':S'), (0x1F620, 0, '>:('),
    (0x1F621, 0, '>:('), (0x1F92C, 0, '#!?'), (0x1F624, 0, '>:('), (0x1F635, 0, 'x_x'),
    (0x1F92F, 0, '(!)'), (0x1F634, 0, 'zzz'), (0x1F60E, 0, 'B)'), (0x1F913, 0, '8)'),
    (0x1F607, 0, 'O:)'), (0x1F608, 0, '>:)'), (0x1F917, 0, '(hali)'), (0x1F92D, 0, ':x'),
    (0x1FAE2, 0, ':x'), (0x1F910, 0, ':x'), (0x1F92B, 0, 'shh'), (0x1F922, 0, ':&'),
    (0x1F92E, 0, ':&'), (0x1F637, 0, ':#'), (0x1F973, 0, '\\o/'), (0x1F97A, 0, ':c'),
    (0x1F972, 0, ":')"), (0x1F480, 0, 'x_x'), (0x1F4A9, 0, '(kakka)'), (0x1F921, 0, ':o)'),
    (0x1F47B, 0, 'buu'), (0x1F916, 0, '[:]'), (0x1F63A, 0, ':3'), (0x1F639, 0, ':3'),
    # Hands and people
    (0x1F44E, 0, '(n)'), (0x1F44C, 0, 'ok'), (0x270C, 1, 'V'), (0x1F91E, 0, '(x)'),
    (0x1F44F, 0, '*taput*'), (0x1F64C, 0, '\\o/'), (0x1F64F, 0, '(kiitos)'),
    (0x1F44B, 0, 'o/'), (0x1F4AA, 0, '(voima)'), (0x1F91D, 0, '(k\xe4tt\xe4)'),
    (0x1F937, 0, '*olkap*'), (0x1F926, 0, '*facepalm'), (0x1F449, 0, '->'),
    (0x1F448, 0, '<-'), (0x1F446, 0, '^'), (0x1F447, 0, 'v'), (0x1FAF5, 0, '(sin\xe4)'),
    (0x1F440, 0, 'o.o'),
    # Hearts
    (0x1F494, 0, '</3'), (0x1F9E1, 0, '<3'), (0x1F49B, 0, '<3'), (0x1F49A, 0, '<3'),
    (0x1F499, 0, '<3'), (0x1F49C, 0, '<3'), (0x1F5A4, 0, '<3'), (0x1F495, 0, '<3'),
    # Symbols
    (0x1F4AF, 0, '100'), (0x2728, 0, '*'), (0x2B50, 0, '*'), (0x26A1, 0, '!'),
    (0x1F4A5, 0, '*b00m*'), (0x2705, 0, '[v]'), (0x2714, 1, 'v'), (0x274C, 0, '[x]'),
    (0x26A0, 1, '(!)'), (0x2753, 0, '?'), (0x2757, 0, '!'), (0x1F4A4, 0, 'zzz'),
    (0x1F4AD, 0, '...'), (0x1F4AC, 0, '...'), (0x1F3B6, 0, '~'), (0x1F3B5, 0, '~'),
    # Days and weather
    (0x1F389, 0, '\\o/'), (0x1F38A, 0, '\\o/'), (0x1F381, 0, '(lahja)'),
    (0x1F382, 0, '(kakku)'), (0x1F384, 0, '(kuusi)'), (0x1F385, 0, '(pukki)'),
    (0x2744, 1, '*'), (0x2600, 1, '(aurinko)'), (0x1F31E, 0, '(aurinko)'),
    (0x26C5, 0, '(pilvi)'), (0x1F327, 1, '(sade)'), (0x1F308, 0, '(sateenk)'),
    (0x1F319, 0, '(kuu)'),
    # Food and drink
    (0x2615, 0, '(kahvi)'), (0x1F37A, 0, '(olut)'), (0x1F37B, 0, '(kippis)'),
    (0x1F377, 0, '(viini)'), (0x1F355, 0, '(pizza)'), (0x1F354, 0, '(burger)'),
    (0x1F35F, 0, '(ranskis)'), (0x1F955, 0, '(porkkana)'), (0x1FAD6, 0, '(tee)'),
    (0x1F36A, 0, '(keksi)'),
    # Animals
    (0x1F439, 0, '(hamsteri)'), (0x1F436, 0, '(koira)'), (0x1F431, 0, '(kissa)'),
    (0x1F98A, 0, '(kettu)'), (0x1F43B, 0, '(karhu)'), (0x1F427, 0, '(pingviini)'),
    (0x1F424, 0, '(tipu)'), (0x1F99C, 0, '(papukaija)'), (0x1F998, 0, '(kenguru)'),
    (0x1F984, 0, '(yksisarv)'),
    # Things
    (0x1F579, 1, '(joystick)'), (0x1F3AE, 0, '(peli)'), (0x1F4BB, 0, '(kone)'),
    (0x1F4F1, 0, '(puhelin)'), (0x1F680, 0, '(raketti)'), (0x1F697, 0, '(auto)'),
    (0x26BD, 0, '(pallo)'), (0x1F3C6, 0, '(pokaali)'), (0x1F4B0, 0, '($)'),
    (0x1F4B8, 0, '($)'), (0x1F4C8, 0, '(nousu)'), (0x1F4C9, 0, '(lasku)'),
    (0x1F4A1, 0, '(idea)'),
    # Flags
    (flag('FI'), 0, '(FI)'), (flag('SE'), 0, '(SE)'), (flag('EE'), 0, '(EE)'),
    (flag('NO'), 0, '(NO)'), (flag('DK'), 0, '(DK)'), (flag('DE'), 0, '(DE)'),
    (flag('FR'), 0, '(FR)'), (flag('GB'), 0, '(GB)'), (flag('US'), 0, '(US)'),
    (flag('UA'), 0, '(UA)'), (flag('EU'), 0, '(EU)'), (flag('JP'), 0, '(JP)'),
]

# Pulina's emoticons (ui/lib.js EMOTICONS), converted when they stand alone
EMOTICONS = [
    (":'(", 0x1F622), (':D', 0x1F601), (';)', 0x1F609), (':)', 0x1F642), (':(', 0x1F641),
    (':P', 0x1F61B), (':p', 0x1F61B), (':S', 0x1F616), (':s', 0x1F616), ('xD', 0x1F606),
    ('XD', 0x1F606), (':O', 0x1F62E), (':o', 0x1F62E), ('<3', 0x2764), (':*', 0x1F618),
    (':/', 0x1F615), (':|', 0x1F610), (':-)', 0x1F642), (':-D', 0x1F601), (':-(', 0x1F641),
    (';-)', 0x1F609), (':-P', 0x1F61B), (':-p', 0x1F61B), (':-/', 0x1F615), (':-|', 0x1F610),
    ('=)', 0x1F642), ('=D', 0x1F601), ('=(', 0x1F641), (':]', 0x1F642), (':>', 0x1F60A),
    ('^^', 0x1F60A), ('^_^', 0x1F60A), ('-_-', 0x1F611), ('o_O', 0x1F928), ('O_o', 0x1F928),
    ('>:(', 0x1F620), (':@', 0x1F620), (':$', 0x1F633), (':x', 0x1F910), (':X', 0x1F910),
    (':3', 0x1F63A), ('D:', 0x1F627), ('xd', 0x1F606), ('</3', 0x1F494),
]

FALLBACK_LEN = 12


def c_str(s):
    out = ''
    for ch in s:
        o = ord(ch)
        if ch in '\\"':
            out += '\\' + ch
        elif 0x20 <= o < 0x7F:
            out += ch
        else:
            out += '\\%03o' % o
    return '"' + out + '"'


def check():
    cps = [e[0] for e in EMOJI]
    dup = {c for c in cps if cps.count(c) > 1}
    if dup:
        sys.exit('duplicate emoji: ' + ', '.join('%X' % c for c in dup))
    for cp, vs, text in EMOJI:
        if len(text.encode('latin-1')) >= FALLBACK_LEN:
            sys.exit('fallback too long: %r' % text)
    for tok, cp in EMOTICONS:
        if cp not in cps:
            sys.exit('emoticon %s has no emoji %X' % (tok, cp))
        if len(tok) > 3:
            sys.exit('emoticon too long: ' + tok)


def write_table(path):
    count = len(EMOJI) + 1
    cps = [0] + [e[0] for e in EMOJI]
    by_cp = sorted(range(1, count), key=lambda i: cps[i])
    lines = [
        '/* emoji_tab.h - made by tools/make_emoji.py from its list; do not edit. */',
        '',
        '#define PU_EMOJI_COUNT %d' % count,
        '#define PU_EMOJI_SORTED %d' % (count - 1),
        '#define PU_EMOTICON_COUNT %d' % len(EMOTICONS),
        '#define PU_FALLBACK_LEN %d' % FALLBACK_LEN,
        '',
        '/* Code point of each emoji; flags are 0x110000 + 26 * letter + letter */',
        'static const unsigned long pu_emoji_cp[PU_EMOJI_COUNT] =',
        '    {',
    ]
    for i in range(0, count, 8):
        lines.append('    ' + ', '.join('0x%05X' % c for c in cps[i:i + 8]) + ',')
    lines += ['    };', '', '/* 1: sent with U+FE0F after it */',
              'static const unsigned char pu_emoji_vs[PU_EMOJI_COUNT] =', '    {']
    vss = [0] + [e[1] for e in EMOJI]
    for i in range(0, count, 24):
        lines.append('    ' + ', '.join(str(v) for v in vss[i:i + 24]) + ',')
    lines += ['    };', '', '/* Indexes 1.. sorted by code point, for lookups */',
              'static const unsigned short pu_emoji_by_cp[PU_EMOJI_SORTED] =', '    {']
    for i in range(0, len(by_cp), 16):
        lines.append('    ' + ', '.join(str(v) for v in by_cp[i:i + 16]) + ',')
    lines += ['    };', '', '/* Shown when there is no picture */',
              'static const char pu_emoji_text[PU_EMOJI_COUNT][PU_FALLBACK_LEN] =', '    {']
    texts = ['[?]'] + [e[2] for e in EMOJI]
    for i in range(0, count, 6):
        lines.append('    ' + ', '.join(c_str(t) for t in texts[i:i + 6]) + ',')
    lines += ['    };', '', '/* Pulina\'s emoticons and the emoji each turns into */',
              'static const char pu_emoticon_tok[PU_EMOTICON_COUNT][4] =', '    {']
    for i in range(0, len(EMOTICONS), 10):
        lines.append('    ' + ', '.join(c_str(t) for t, _ in EMOTICONS[i:i + 10]) + ',')
    lines += ['    };', '', 'static const unsigned short pu_emoticon_emoji[PU_EMOTICON_COUNT] =', '    {']
    idx = [cps.index(cp) for _, cp in EMOTICONS]
    for i in range(0, len(idx), 16):
        lines.append('    ' + ', '.join(str(v) for v in idx[i:i + 16]) + ',')
    lines += ['    };', '']
    with open(path, 'w', newline='\r\n') as f:
        f.write('\n'.join(lines))
    print('%s: %d emoji, %d emoticons' % (path, count, len(EMOTICONS)))


def png_name(cp):
    if cp >= 0x110000:
        n = cp - 0x110000
        return '%x-%x.png' % (0x1F1E6 + n // 26, 0x1F1E6 + n % 26)
    return '%x.png' % cp


def unknown_picture(size):
    """Index 0: a grey rounded square with a question mark."""
    from PIL import Image, ImageDraw
    big = size * 8
    img = Image.new('RGBA', (big, big), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle((big // 10, big // 10, big - big // 10, big - big // 10),
                        radius=big // 5, fill=(150, 160, 185, 255))
    w = big // 12
    d.arc((big * 3 // 10, big * 2 // 10, big * 7 // 10, big * 5 // 10), 180, 90,
          fill=(255, 255, 255, 255), width=w)
    d.line((big // 2, big * 5 // 10, big // 2, big * 63 // 100), fill=(255, 255, 255, 255), width=w)
    d.ellipse((big // 2 - w, big * 72 // 100, big // 2 + w, big * 72 // 100 + 2 * w),
              fill=(255, 255, 255, 255))
    return img.resize((size, size), Image.LANCZOS)


def write_dat(path, png_dir, size):
    from PIL import Image
    pictures = [unknown_picture(size)]
    missing = []
    for cp, vs, text in EMOJI:
        src = os.path.join(png_dir, png_name(cp))
        if not os.path.exists(src) and vs:
            src = os.path.join(png_dir, png_name(cp)[:-4] + '-fe0f.png')
        if os.path.exists(src):
            img = Image.open(src).convert('RGBA').resize((size, size), Image.LANCZOS)
        else:
            missing.append(png_name(cp))
            img = pictures[0]
        pictures.append(img)
    with open(path, 'wb') as f:
        f.write(b'PEMO')
        f.write(bytes([1, size]))
        f.write(len(pictures).to_bytes(2, 'little'))
        for img in pictures:
            f.write(img.tobytes())
    print('%s: %d pictures of %dx%d, %d bytes' % (path, len(pictures), size, size, os.path.getsize(path)))
    if missing:
        print('no picture for: ' + ' '.join(missing))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--png', help='folder of Twemoji PNGs')
    ap.add_argument('--size', type=int, default=13, help='picture size in pixels')
    ap.add_argument('--names', action='store_true', help='list the PNG files needed, and stop')
    args = ap.parse_args()
    check()
    if args.names:
        print('\n'.join(png_name(cp) for cp, vs, text in EMOJI))
        return
    write_table(os.path.join(ROOT, 'emoji_tab.h'))
    if args.png:
        write_dat(os.path.join(ROOT, 'emoji.dat'), args.png, args.size)


if __name__ == '__main__':
    main()
