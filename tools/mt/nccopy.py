#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Copies files and reads the copy back past the file cache: the external drive (ExFAT) has lost written data that looked
right from the cache.  nccopy.py <src> <dst>   (files or folders; "._*" files are left out; FAIL and exit 1 on a difference)"""
import hashlib, os, pathlib, shutil, sys
try:
    import fcntl
except ImportError:
    fcntl = None

def digest(path):
    fd = os.open(path, os.O_RDONLY)
    try:
        if fcntl and sys.platform == 'darwin':
            fcntl.fcntl(fd, 48, 1)   # F_NOCACHE
        h = hashlib.sha256()
        while True:
            b = os.read(fd, 1 << 20)
            if not b: return h.hexdigest()
            h.update(b)
    finally:
        os.close(fd)

def copy(src, dst):
    if src.is_dir():
        dst.mkdir(parents=True, exist_ok=True)
        for p in sorted(src.iterdir()):
            if not p.name.startswith('._'): copy(p, dst / p.name)
        return
    want = digest(src)
    shutil.copyfile(src, dst)
    shutil.copymode(src, dst)
    with open(dst, 'rb') as f: os.fsync(f.fileno())
    if digest(dst) != want:
        sys.exit(f'FAIL: {dst} does not read back as {src}')

if __name__ == '__main__':
    copy(pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2]))
