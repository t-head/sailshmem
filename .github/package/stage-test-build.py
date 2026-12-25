# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
"""Expose runnable build outputs at the paths used by sailSHMEM test suites."""
import filecmp
import os
import shutil
import sys
from pathlib import Path


def stage_test_build(build, stage):
    native = stage / 'sailSHMEM_build'
    dev = stage / 'sailSHMEM' / 'build'
    (dev / 'src').mkdir(parents=True)
    for name in ('lib', 'bin', 'include'):
        (dev / 'src' / name).symlink_to(os.path.relpath(native / name, dev / 'src'))

    for tree in ('perftest', 'examples', 'test'):
        for directory, subdirs, files in os.walk(build / tree):
            subdirs[:] = [d for d in subdirs if d not in ('CMakeFiles', '_deps', 'PPU_SDK')]
            for name in files:
                src = Path(directory) / name
                if src.is_symlink() or not (os.access(src, os.X_OK) or src.suffix in ('.hgbin', '.args')):
                    continue
                dest = dev / src.relative_to(build)
                dest.parent.mkdir(parents=True, exist_ok=True)
                # Native examples are flat, while source-tree consumers expect
                # the build hierarchy. Link identical installed binaries only.
                installed = native / 'bin' / (Path(tree, name) if tree == 'examples' else src.relative_to(build))
                if installed.is_file() and filecmp.cmp(src, installed, shallow=False):
                    dest.symlink_to(os.path.relpath(installed, dest.parent))
                else:
                    shutil.copy2(src, dest)

    for path in stage.rglob('*'):
        if path.name in ('PPU_SDK', '.git', 'nvshmem-wrapper') or path.suffix == '.run':
            raise ValueError(f'unexpected test package member: {path.relative_to(stage)}')
        if path.is_symlink():
            path.resolve(strict=True).relative_to(stage.resolve())  # self-contained and relocatable
            if os.path.isabs(os.readlink(path)):
                raise ValueError(f'absolute symlink in test package: {path.relative_to(stage)}')


if __name__ == '__main__':
    stage_test_build(*(Path(arg) for arg in sys.argv[1:]))
