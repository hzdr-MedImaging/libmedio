#!/usr/bin/env python3
#
# libmedio - C++ I/O Library for loading/saving medical data formats
#            https://github.com/hzdr-MedImaging/libmedio
#
# Copyright (C) 2004-2026 hzdr.de and contributors
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#   http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#
"""Makes the certificates of the tests of DICOM over TLS.

    python3 generate_certificates.py [output directory]

The tests need application entities with certificates: a node and a client that trust
each other, and one that nobody trusts. Written are, as PEM files:

  authority.crt   the certificate of the authority of the tests, which signs the others:
                  what the application entities of the tests trust
  node.crt        the certificate of a node at this host: for the address 127.0.0.1 and
                  the name localhost, signed by the authority
  client.crt      the certificate of a client, signed by the authority
  misnamed.crt    a certificate of the node for another host (elsewhere.invalid): a
                  client that verifies the host does not accept it
  stranger.crt    a certificate signed by itself, which the authority does not know

The private keys are the files authority.key, node.key (also the key of misnamed.crt),
client.key and stranger.key of this directory. They are part of the test data and no
secrets: use them for nothing else. A key that is missing is made (RSA, 2048 bits), which
changes the certificates made with it.

The certificates are made from the keys alone, with fixed serial numbers and dates
(valid from 2019 to 2119) and signatures that do not depend on chance (RSA with
PKCS #1 v1.5 and SHA-256), so that the script writes the same files again. Needs the
Python package cryptography.
"""

import datetime
import ipaddress
import os
import shutil
import sys

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

HERE = os.path.dirname(os.path.abspath(__file__))
# (The TLS of macOS accepts certificates of servers for at most 825 days if they were
# issued after June 2019; older ones can be valid for longer, as test data has to be.)
NOT_BEFORE = datetime.datetime(2019, 1, 1, 0, 0, 0)
NOT_AFTER = datetime.datetime(2119, 1, 1, 0, 0, 0)


def key_of(name, out):
    """The private key of a name: the file of this directory, or a new one."""
    path = os.path.join(HERE, name + '.key')
    target = os.path.join(out, name + '.key')
    if os.path.isfile(path):
        with open(path, 'rb') as f:
            key = serialization.load_pem_private_key(f.read(), password=None)
        if os.path.abspath(path) != os.path.abspath(target):
            shutil.copyfile(path, target)
        return key
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    with open(target, 'wb') as f:
        f.write(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.TraditionalOpenSSL,
                                  serialization.NoEncryption()))
    print('made the new key %s.key' % name)
    return key


def name_of(common_name):
    return x509.Name([x509.NameAttribute(NameOID.ORGANIZATION_NAME, 'libmedio test suite'),
                      x509.NameAttribute(NameOID.COMMON_NAME, common_name)])


def certificate(serial, subject, key, issuer, issuer_key, authority=False, hosts=None, client=False):
    builder = (x509.CertificateBuilder()
               .subject_name(name_of(subject))
               .issuer_name(name_of(issuer))
               .public_key(key.public_key())
               .serial_number(serial)
               .not_valid_before(NOT_BEFORE)
               .not_valid_after(NOT_AFTER)
               .add_extension(x509.BasicConstraints(ca=authority, path_length=None), critical=True)
               .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), critical=False)
               .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(issuer_key.public_key()), critical=False))
    if authority:
        builder = builder.add_extension(x509.KeyUsage(digital_signature=True, content_commitment=False, key_encipherment=False,
                                                      data_encipherment=False, key_agreement=False, key_cert_sign=True,
                                                      crl_sign=True, encipher_only=False, decipher_only=False), critical=True)
    else:
        usages = [ExtendedKeyUsageOID.CLIENT_AUTH] if client else [ExtendedKeyUsageOID.SERVER_AUTH, ExtendedKeyUsageOID.CLIENT_AUTH]
        builder = builder.add_extension(x509.KeyUsage(digital_signature=True, content_commitment=False, key_encipherment=True,
                                                      data_encipherment=False, key_agreement=False, key_cert_sign=False,
                                                      crl_sign=False, encipher_only=False, decipher_only=False), critical=True)
        builder = builder.add_extension(x509.ExtendedKeyUsage(usages), critical=False)
    if hosts:
        names = []
        for host in hosts:
            try:
                names.append(x509.IPAddress(ipaddress.ip_address(host)))
            except ValueError:
                names.append(x509.DNSName(host))
        builder = builder.add_extension(x509.SubjectAlternativeName(names), critical=False)
    # (the padding of PKCS #1 v1.5 has no random part: the signature is the same every time)
    return builder.sign(issuer_key, hashes.SHA256(), rsa_padding=padding.PKCS1v15())


def write(out, name, cert):
    with open(os.path.join(out, name + '.crt'), 'wb') as f:
        f.write(cert.public_bytes(serialization.Encoding.PEM))


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else HERE
    os.makedirs(out, exist_ok=True)

    authority = key_of('authority', out)
    node = key_of('node', out)
    client = key_of('client', out)
    stranger = key_of('stranger', out)

    write(out, 'authority', certificate(1, 'Authority of the tests', authority, 'Authority of the tests', authority, authority=True))
    write(out, 'node', certificate(2, 'Node of the tests', node, 'Authority of the tests', authority,
                                   hosts=['127.0.0.1', 'localhost']))
    write(out, 'client', certificate(3, 'Client of the tests', client, 'Authority of the tests', authority, client=True))
    write(out, 'misnamed', certificate(4, 'Node at another host', node, 'Authority of the tests', authority,
                                       hosts=['elsewhere.invalid']))
    write(out, 'stranger', certificate(5, 'Stranger', stranger, 'Stranger', stranger, hosts=['127.0.0.1', 'localhost']))
    print('wrote the certificates into %s' % out)


if __name__ == '__main__':
    main()
