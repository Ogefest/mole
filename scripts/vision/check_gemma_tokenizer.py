#!/usr/bin/env python3
"""Checks that the tokenizer Mole writes in C++ for SigLIP 2 gives the same ids
as the reference implementation, from the 4 MB tokenizer.model alone.

For re-measuring only, like the other scripts here. It answers one question for
ADR-0108: can the text half of SigLIP 2 be tokenised without a tokenizer
library and without the 34 MB tokenizer.json? The algorithm below is the one
src/modules/vision implements, written out in Python so that it can be held
against Hugging Face's `tokenizers` on every string in the fixtures and more.

The algorithm (SentencePiece BPE, as Gemma's model is configured):

  1. Lowercase -- SigLIP 2 was trained on lowercased text -- and replace every
     space with U+2581. No prefix is added.
  2. Split into Unicode code points. A code point that is not a piece is
     replaced by the byte pieces <0xNN> of its UTF-8 encoding.
  3. Repeatedly merge the adjacent pair whose concatenation is a piece with the
     highest score; on a tie, the leftmost. Stop when no pair is a piece.
  4. Map pieces to ids, append <eos>, cut at 64 and pad with <pad> to 64.

tokenizer.model is a protobuf: field 1 repeats a SentencePiece message whose
field 1 is the piece (string), field 2 its score (float32) and field 3 its type
(1 normal, 2 unknown, 3 control, 4 user defined, 6 byte). Nothing else in it is
needed. Parsing that takes a varint reader and forty lines.

Usage: check_gemma_tokenizer.py tokenizer.model tokenizer.json [QUERIES.json...]
"""

import json
import struct
import sys

from tokenizers import Tokenizer


def varint(data, i):
    shift = value = 0
    while True:
        b = data[i]
        i += 1
        value |= (b & 0x7F) << shift
        if not b & 0x80:
            return value, i
        shift += 7


def fields(data):
    i = 0
    while i < len(data):
        key, i = varint(data, i)
        number, wire = key >> 3, key & 7
        if wire == 0:
            value, i = varint(data, i)
        elif wire == 1:
            value, i = data[i:i + 8], i + 8
        elif wire == 2:
            length, i = varint(data, i)
            value, i = data[i:i + length], i + length
        elif wire == 5:
            value, i = data[i:i + 4], i + 4
        else:
            raise ValueError(f"wire type {wire}")
        yield number, wire, value


def load(path):
    pieces = []  # (text, score, type)
    for number, _, value in fields(open(path, "rb").read()):
        if number != 1:
            continue
        text, score, kind = "", 0.0, 1
        for n, _, v in fields(value):
            if n == 1:
                text = v.decode("utf-8")
            elif n == 2:
                score = struct.unpack("<f", v)[0]
            elif n == 3:
                kind = v
        pieces.append((text, score, kind))
    return pieces


class Gemma:
    def __init__(self, path):
        self.pieces = load(path)
        self.ids = {}
        self.scores = {}
        for index, (text, score, kind) in enumerate(self.pieces):
            self.ids.setdefault(text, index)
            # Only normal and user-defined pieces take part in merging; control
            # pieces (<eos>, <pad>) and byte pieces are reached by name.
            if kind in (1, 4):
                self.scores[text] = score
        self.eos, self.pad = self.ids["<eos>"], self.ids["<pad>"]

    def encode(self, text, length=64):
        text = text.lower().replace(" ", "▁")
        symbols = []
        for ch in text:
            if ch in self.ids and self.pieces[self.ids[ch]][2] in (1, 4):
                symbols.append(ch)
            else:
                symbols.extend(f"<0x{b:02X}>" for b in ch.encode("utf-8"))
        while True:
            best, where = None, -1
            for i in range(len(symbols) - 1):
                score = self.scores.get(symbols[i] + symbols[i + 1])
                if score is not None and (best is None or score > best):
                    best, where = score, i
            if where < 0:
                break
            symbols[where:where + 2] = [symbols[where] + symbols[where + 1]]
        ids = [self.ids[s] for s in symbols][:length - 1] + [self.eos]
        return ids + [self.pad] * (length - len(ids))


def main():
    mine = Gemma(sys.argv[1])
    reference = Tokenizer.from_file(sys.argv[2])
    strings = [
        "pies na plaży", "prezentacja wyniki", "Zażółć gęślą jaźń", "ŹRÓDŁO DANYCH",
        "Straße im Winter, Größe 42", "a dog on a beach!", "café — naïve façade", "1234 5678",
        "emoji 🐕 and CJK 北京", "  two  spaces ", "", "x" * 200, "łódź/kraków; gdańsk?",
    ]
    for path in sys.argv[3:]:
        for entry in json.load(open(path, encoding="utf-8")).values():
            strings.extend(entry.values())
    failures = 0
    for s in strings:
        a, b = mine.encode(s), reference.encode(s.lower()).ids[:64]
        if b[-1] != reference.token_to_id("<pad>") and len(b) == 64:
            b = b[:63] + [mine.eos]  # the reference truncates after appending
        if a != b:
            failures += 1
            print("DIFFERS:", repr(s), a[:12], b[:12])
    print(f"{len(strings) - failures} of {len(strings)} strings tokenised identically")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
