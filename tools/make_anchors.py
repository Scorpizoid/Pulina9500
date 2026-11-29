"""Makes anchors.c: the trust anchors BearSSL checks chat.pulina.fi's certificate
chain against, as br_x509_trust_anchor structs (subject DN + public key).

    python tools/make_anchors.py tools/anchors/isrg-root-x1.pem tools/anchors/chain3.pem tools/anchors/chain2.pem

isrg-root-x1.pem comes from the Windows certificate store. ISRG Root X2 and Root YE
are taken from the chain chat.pulina.fi sends (chain3.pem = X2, cross-signed by X1;
chain2.pem = Root YE, signed by X2), after `openssl verify` checked that chain
against X1. A trust anchor is only a name and a key, and those are the same in a
cross-signed copy as in the self-signed root.

Root YE comes first: the server's YE2 intermediate is issued by it, so BearSSL stops
there and the 9500 has one signature less to check.
"""

import base64
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

OID_RSA = bytes.fromhex('2a864886f70d010101')      # 1.2.840.113549.1.1.1
OID_EC = bytes.fromhex('2a8648ce3d0201')           # 1.2.840.10045.2.1
CURVES = {
    bytes.fromhex('2a8648ce3d030107'): 'BR_EC_secp256r1',
    bytes.fromhex('2b81040022'): 'BR_EC_secp384r1',
    bytes.fromhex('2b81040023'): 'BR_EC_secp521r1',
}


def tlv(data, pos):
    """One DER element at pos: (tag, start of contents, end of contents)."""
    tag = data[pos]
    n = data[pos + 1]
    pos += 2
    if n & 0x80:
        k = n & 0x7F
        n = int.from_bytes(data[pos:pos + k], 'big')
        pos += k
    return tag, pos, pos + n


def children(data, start, end):
    out = []
    while start < end:
        tag, s, e = tlv(data, start)
        out.append((tag, start, s, e))     # tag, element start, contents start, end
        start = e
    return out


def read_pem(path):
    text = open(path, encoding='ascii').read()
    body = text.split('-----BEGIN CERTIFICATE-----')[1].split('-----END CERTIFICATE-----')[0]
    return base64.b64decode(''.join(body.split()))


def anchor(der):
    _, s, e = tlv(der, 0)                              # Certificate
    tbs = children(der, s, e)[0]
    fields = children(der, tbs[2], tbs[3])
    if fields[0][0] == 0xA0:                           # [0] version
        fields = fields[1:]
    subject = fields[4]
    spki = fields[5]
    dn = der[subject[1]:subject[3]]
    alg, bits = children(der, spki[2], spki[3])
    alg_parts = children(der, alg[2], alg[3])
    oid = der[alg_parts[0][2]:alg_parts[0][3]]
    key = der[bits[2] + 1:bits[3]]                     # BIT STRING without its unused-bits byte
    if oid == OID_EC:
        curve = CURVES[der[alg_parts[1][2]:alg_parts[1][3]]]
        return dn, ('ec', curve, key)
    if oid == OID_RSA:
        n, e = children(key, tlv(key, 0)[1], len(key))
        nv = key[n[2]:n[3]].lstrip(b'\0')
        ev = key[e[2]:e[3]].lstrip(b'\0')
        return dn, ('rsa', nv, ev)
    raise SystemExit('unknown key type')


def c_bytes(name, data):
    lines = ['static const unsigned char %s[] = {' % name]
    for i in range(0, len(data), 12):
        lines.append('    ' + ', '.join('0x%02X' % b for b in data[i:i + 12]) + ',')
    lines.append('};')
    return lines


def main():
    names = ['Root YE', 'ISRG Root X2', 'ISRG Root X1']
    order = [sys.argv[3], sys.argv[2], sys.argv[1]]    # Root YE, X2, X1
    out = ['/* anchors.c - made by tools/make_anchors.py; do not edit.',
           " * The roots chat.pulina.fi's chain is checked against: " + ', '.join(names) + '. */',
           '', '#include "pulhttps.h"', '']
    body = []
    for i, path in enumerate(order):
        dn, key = anchor(read_pem(path))
        out += c_bytes('TA%d_DN' % i, dn)
        body.append('    a[%d].dn.data = (unsigned char *)TA%d_DN;' % (i, i))
        body.append('    a[%d].dn.len = sizeof TA%d_DN;' % (i, i))
        body.append('    a[%d].flags = BR_X509_TA_CA;' % i)
        if key[0] == 'ec':
            out += c_bytes('TA%d_EC_Q' % i, key[2])
            body.append('    a[%d].pkey.key_type = BR_KEYTYPE_EC;' % i)
            body.append('    a[%d].pkey.key.ec.curve = %s;' % (i, key[1]))
            body.append('    a[%d].pkey.key.ec.q = (unsigned char *)TA%d_EC_Q;' % (i, i))
            body.append('    a[%d].pkey.key.ec.qlen = sizeof TA%d_EC_Q;' % (i, i))
        else:
            out += c_bytes('TA%d_RSA_N' % i, key[1])
            out += c_bytes('TA%d_RSA_E' % i, key[2])
            body.append('    a[%d].pkey.key_type = BR_KEYTYPE_RSA;' % i)
            body.append('    a[%d].pkey.key.rsa.n = (unsigned char *)TA%d_RSA_N;' % (i, i))
            body.append('    a[%d].pkey.key.rsa.nlen = sizeof TA%d_RSA_N;' % (i, i))
            body.append('    a[%d].pkey.key.rsa.e = (unsigned char *)TA%d_RSA_E;' % (i, i))
            body.append('    a[%d].pkey.key.rsa.elen = sizeof TA%d_RSA_E;' % (i, i))
        out.append('')
    out += ['/* Filled in at run time: no writable static data on Symbian, and C89 cannot',
            ' * initialise the EC member of the key union. */',
            'int ph_anchors_init(br_x509_trust_anchor *a, int max)',
            '{',
            '    if (max < %d)' % len(order),
            '        return 0;'] + body + ['    return %d;' % len(order), '}', '']
    path = os.path.join(ROOT, 'anchors.c')
    with open(path, 'w', newline='\r\n') as f:
        f.write('\n'.join(out))
    print('%s: %d anchors' % (path, len(order)))


if __name__ == '__main__':
    main()
