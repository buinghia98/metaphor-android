#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The manifest of a test build beside the app: its own id, name and version.   test_manifest.py <manifest> <id> <label> [version [version code]]
The package itself is changed, not renamed by aapt afterwards: the app looks its icons up under its own id. The classes keep their names."""
import re, sys
from xml.sax.saxutils import escape
path, app, label, version, code = (sys.argv[1:] + ['', ''])[:5]
if code and not code.isdigit(): sys.exit(f'version code {code}: a number is wanted')
text = open(path, encoding='utf-8').read()
for pattern, value, count in ((r'(\spackage=")[^"]*"', app, 1), (r'(android:label=")[^"]*"', label, 2), (r'(android:versionName=")[^"]*"', version, 1),
                              (r'(android:versionCode=")[^"]*"', code, 1)):
    if not value: continue
    text, n = re.subn(pattern, lambda m: m.group(1) + escape(value, {'"': '&quot;'}) + '"', text)
    if n != count: sys.exit(f'{path}: {pattern} found {n} times, not {count}')
open(path, 'w', encoding='utf-8').write(text)
