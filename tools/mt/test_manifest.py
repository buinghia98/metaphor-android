#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The manifest of a test build beside the app: its own id, name and version.   test_manifest.py <manifest> <id> <label> [version]
The package itself is changed, not renamed by aapt afterwards: the app looks its icons up under its own id. The classes keep their names."""
import re, sys
from xml.sax.saxutils import escape
path, app, label, version = sys.argv[1:4] + [sys.argv[4] if len(sys.argv) > 4 else '']
text = open(path, encoding='utf-8').read()
for pattern, value, count in ((r'(\spackage=")[^"]*"', app, 1), (r'(android:label=")[^"]*"', label, 2), (r'(android:versionName=")[^"]*"', version, 1)):
    if not value: continue
    text, n = re.subn(pattern, lambda m: m.group(1) + escape(value, {'"': '&quot;'}) + '"', text)
    if n != count: sys.exit(f'{path}: {pattern} found {n} times, not {count}')
open(path, 'w', encoding='utf-8').write(text)
