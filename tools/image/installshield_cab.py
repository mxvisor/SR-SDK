#!/usr/bin/env python3
#
#  Copyright (C) 2026 mxvisor
#
#  Permission is hereby granted, free of charge, to any person obtaining a copy of
#  this software and associated documentation files (the "Software"), to deal
#  in the Software without restriction, including without limitation the rights
#  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
#  copies of the Software, and to permit persons to whom the Software is
#  furnished to do so, subject to the following conditions:
#
#  The above copyright notice and this permission notice shall be included in all
#  copies or substantial portions of the Software.
#
#  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
#  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
#  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
#  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
#  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
#  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
#  SOFTWARE.
#

"""InstallShield 5+ cabinet support through the optional `unshield` utility."""

import os
import shutil
import subprocess

MAGIC = b'ISc('


def is_installshield_cab(path):
    with open(path, 'rb') as stream:
        return stream.read(len(MAGIC)) == MAGIC


def _unshield():
    executable = shutil.which('unshield')
    if not executable:
        raise RuntimeError(
            'InstallShield 5+ cabinet detected; install the `unshield` utility to extract it')
    return executable


def list_contents(path):
    result = subprocess.run([_unshield(), 'l', path], check=False)
    if result.returncode:
        raise RuntimeError('unshield could not list %s (exit status %d)' %
                           (path, result.returncode))


def extract(path, out_dir):
    executable = _unshield()
    os.makedirs(out_dir, exist_ok=True)
    result = subprocess.run([executable, '-d', out_dir, 'x', path], check=False)
    if result.returncode:
        raise RuntimeError('unshield could not extract %s (exit status %d)' %
                           (path, result.returncode))
