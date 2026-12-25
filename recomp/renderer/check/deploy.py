"""Copies the built program where it is run. A program that is running cannot be overwritten, but can be renamed: it moves aside."""
import os
import shutil
import sys


def put(source, folder):
    target = os.path.join(folder, os.path.basename(source))
    new = target + ".new"
    shutil.copy2(source, new)
    try:
        os.replace(new, target)
    except PermissionError:
        aside = target + ".old"
        n = 0
        while os.path.exists(aside):
            try:
                os.remove(aside)
            except PermissionError:
                n += 1
                aside = f"{target}.old{n}"
        os.rename(target, aside)
        os.replace(new, target)
    print(target)


for name in sys.argv[1:-1]:
    put(name, sys.argv[-1])
