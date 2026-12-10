#!/usr/bin/env python3
"""Reads the text fixtures with Tesseract and scores them the way
measure_ocr.py scores PaddleOCR, as the yardstick ADR-0108 compares against.

Tesseract is not a candidate for Mole -- it would be a second engine, and
either a system package or a three-platform build -- so this exists only to
say whether the chosen models read Polish at least as well as the engine most
people would reach for. For re-measuring only; see README.md.

Usage: measure_tesseract.py [--tesseract PATH] [--languages pol+eng] FIXTURES_DIR
"""

import argparse
import glob
import os
import subprocess
import time

from measure_ocr import flat, fold, levenshtein, words


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--tesseract", default="tesseract")
    parser.add_argument("--languages", default="pol+eng")
    parser.add_argument("fixtures")
    args = parser.parse_args()

    version = subprocess.run([args.tesseract, "--version"], capture_output=True, text=True).stdout.splitlines()[0]
    print(f"{version}, languages {args.languages}, one thread")
    totals = {"chars": 0, "errors": 0, "folded": 0, "words": 0, "found": 0, "seconds": 0.0, "n": 0}
    for path in sorted(glob.glob(os.path.join(args.fixtures, "*.png"))):
        truth = open(path[:-4] + ".txt", encoding="utf-8").read().strip()
        start = time.perf_counter()
        read = subprocess.run([args.tesseract, path, "-", "-l", args.languages, "--psm", "3"],
                              capture_output=True, text=True, env={**os.environ, "OMP_THREAD_LIMIT": "1"}).stdout
        seconds = time.perf_counter() - start
        errors = levenshtein(flat(truth), flat(read))
        folded = levenshtein(fold(flat(truth)), fold(flat(read)))
        expected, got = words(truth), words(read)
        found = len(expected & got)
        for k, v in (("chars", len(flat(truth))), ("errors", errors), ("folded", folded), ("words", len(expected)),
                     ("found", found), ("seconds", seconds), ("n", 1)):
            totals[k] += v
        print(f"{os.path.basename(path):28s} CER {errors / len(flat(truth)):6.2%}  "
              f"folded {folded / len(flat(truth)):6.2%}  words {found}/{len(expected)}  {seconds * 1000:7.0f} ms")
    print(f"{'ALL':28s} CER {totals['errors'] / totals['chars']:6.2%}  folded {totals['folded'] / totals['chars']:6.2%}"
          f"  words {totals['found']}/{totals['words']}  {totals['seconds'] / totals['n'] * 1000:7.0f} ms per image")


if __name__ == "__main__":
    main()
