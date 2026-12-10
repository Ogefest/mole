#!/usr/bin/env python3
"""Measures how well an image-and-text embedding pair finds a photograph from a
description, in Polish, English and German.

For re-measuring only, like measure_ocr.py beside it: nothing in the build runs
this, and Python is allowed here and nowhere else. See README.md.

Every photograph in tests/data/vision/photos is embedded, every query in its
queries.json is embedded, and each query ranks all the photographs by cosine
similarity. recall@k is the share of queries whose own photograph is among the
first k. The similarities of matching and of non-matching pairs are reported as
well, because the threshold below which a shows: result is noise is calibrated
from them.

Two families, each preprocessed the way Mole does it in C++:

  siglip2      SigLIP 2. The image is scaled to 224 x 224 without cropping,
               to [-1, 1]. The text is lowercased, tokenised with the Gemma
               tokenizer (an <eos> appended), padded with <pad> to 64 tokens,
               and the model's pooler_output is the embedding.
  mclip        clip-ViT-B-32-multilingual-v1 for the text: WordPiece, cased,
               [CLS] ... [SEP], at most 128 tokens; the mean of the token
               states under the attention mask; the 768 x 512 dense layer
               (no bias, no activation) from 2_Dense. OpenAI's CLIP ViT-B/32
               vision model for the image: the short side scaled to 224 with
               bicubic resampling, the centre 224 x 224 cut out, normalised
               with CLIP's mean and deviation; image_embeds is the embedding.

Usage:
  measure_embedding.py --family siglip2 --image V.onnx --text T.onnx \\
      --tokenizer tokenizer.json PHOTOS_DIR
  measure_embedding.py --family mclip --image V.onnx --text T.onnx \\
      --tokenizer tokenizer.json --dense 2_Dense/model.safetensors PHOTOS_DIR
"""

import argparse
import json
import os
import struct
import time

import numpy as np
import onnxruntime as ort
from PIL import Image
from tokenizers import Tokenizer

CLIP_MEAN = np.array([0.48145466, 0.4578275, 0.40821073], dtype=np.float32)
CLIP_STD = np.array([0.26862954, 0.26130258, 0.27577711], dtype=np.float32)


def session(path, threads):
    options = ort.SessionOptions()
    options.intra_op_num_threads = threads
    options.inter_op_num_threads = 1
    options.log_severity_level = 3
    return ort.InferenceSession(path, options, providers=["CPUExecutionProvider"])


def unit(v):
    return v / np.linalg.norm(v, axis=-1, keepdims=True)


def read_safetensors(path):
    """The one tensor in 2_Dense/model.safetensors: an eight-byte header length,
    a JSON header, then the raw little-endian floats. Mole reads it the same way."""
    with open(path, "rb") as f:
        (length,) = struct.unpack("<Q", f.read(8))
        header = json.loads(f.read(length))
        data = f.read()
    (name, info), = [(k, v) for k, v in header.items() if k != "__metadata__"]
    start, end = info["data_offsets"]
    assert info["dtype"] == "F32", info
    return np.frombuffer(data[start:end], dtype="<f4").reshape(info["shape"])


class Siglip2:
    def __init__(self, args):
        self.image = session(args.image, args.threads)
        self.text = session(args.text, args.threads)
        self.tokenizer = Tokenizer.from_file(args.tokenizer)
        self.pad = self.tokenizer.token_to_id("<pad>")

    def embed_image(self, path):
        im = Image.open(path).convert("RGB").resize((224, 224), Image.BILINEAR)
        x = (np.asarray(im, dtype=np.float32) / 255.0 - 0.5) / 0.5
        return unit(self.image.run(["pooler_output"], {"pixel_values": x.transpose(2, 0, 1)[None]})[0][0])

    def tokens(self, text):
        ids = self.tokenizer.encode(text.lower()).ids[:64]
        return ids + [self.pad] * (64 - len(ids))

    def embed_text(self, text):
        ids = np.array([self.tokens(text)], dtype=np.int64)
        return unit(self.text.run(["pooler_output"], {"input_ids": ids})[0][0])


class MultilingualClip:
    def __init__(self, args):
        self.image = session(args.image, args.threads)
        self.text = session(args.text, args.threads)
        self.tokenizer = Tokenizer.from_file(args.tokenizer)
        self.tokenizer.no_padding()
        self.tokenizer.enable_truncation(128)
        self.dense = read_safetensors(args.dense)  # (512, 768)

    def embed_image(self, path):
        im = Image.open(path).convert("RGB")
        w, h = im.size
        scale = 224 / min(w, h)
        im = im.resize((max(224, round(w * scale)), max(224, round(h * scale))), Image.BICUBIC)
        w, h = im.size
        left, top = (w - 224) // 2, (h - 224) // 2
        im = im.crop((left, top, left + 224, top + 224))
        x = (np.asarray(im, dtype=np.float32) / 255.0 - CLIP_MEAN) / CLIP_STD
        return unit(self.image.run(["image_embeds"], {"pixel_values": x.transpose(2, 0, 1)[None]})[0][0])

    def tokens(self, text):
        return self.tokenizer.encode(text).ids

    def embed_text(self, text):
        ids = np.array([self.tokens(text)], dtype=np.int64)
        mask = np.ones_like(ids)
        states = self.text.run(["last_hidden_state"], {"input_ids": ids, "attention_mask": mask})[0][0]
        pooled = states.mean(axis=0)
        return unit(self.dense @ pooled)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--family", choices=["siglip2", "mclip"], required=True)
    parser.add_argument("--image", required=True)
    parser.add_argument("--text", required=True)
    parser.add_argument("--tokenizer", required=True)
    parser.add_argument("--dense")
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--json")
    parser.add_argument("photos")
    args = parser.parse_args()

    model = Siglip2(args) if args.family == "siglip2" else MultilingualClip(args)
    queries = json.load(open(os.path.join(args.photos, "queries.json"), encoding="utf-8"))
    names = sorted(queries)

    start = time.perf_counter()
    images = np.stack([model.embed_image(os.path.join(args.photos, n + ".jpg")) for n in names])
    per_image = (time.perf_counter() - start) / len(names)

    report = {"dimension": int(images.shape[1]), "per_image_ms": per_image * 1000, "languages": {}}
    positives, negatives, text_seconds, text_count = [], [], 0.0, 0
    for language in ("pl", "en", "de"):
        hits1 = hits5 = 0
        misses = []
        for i, name in enumerate(names):
            start = time.perf_counter()
            q = model.embed_text(queries[name][language])
            text_seconds += time.perf_counter() - start
            text_count += 1
            scores = images @ q
            order = list(np.argsort(-scores))
            rank = order.index(i)
            hits1 += rank == 0
            hits5 += rank < 5
            if rank >= 5:
                misses.append(f"{queries[name][language]} -> {names[order[0]]} (own at {rank + 1})")
            positives.append(float(scores[i]))
            negatives.extend(float(s) for j, s in enumerate(scores) if j != i)
        report["languages"][language] = {"recall@1": hits1 / len(names), "recall@5": hits5 / len(names),
                                         "misses": misses}
    report["per_query_ms"] = text_seconds / text_count * 1000

    # Descriptions of things that are in none of the photographs. Whatever they
    # score is what noise scores, and a threshold has to sit above it.
    unrelated_path = os.path.join(args.photos, "unrelated.json")
    unrelated = []
    if os.path.exists(unrelated_path):
        for entry in json.load(open(unrelated_path, encoding="utf-8")).values():
            for text in entry.values():
                unrelated.append(float((images @ model.embed_text(text)).max()))
    report["unrelated_best"] = unrelated

    # The threshold: the highest value that keeps at least 95% of the matching
    # pairs, reported beside what it lets through.
    p_all = np.sort(np.array(positives))
    threshold = float(p_all[int(len(p_all) * 0.05)])
    report["threshold"] = {
        "value": threshold,
        "matching_kept": float((np.array(positives) >= threshold).mean()),
        "other_pairs_above": float((np.array(negatives) >= threshold).mean()),
        "unrelated_queries_with_any_result": float((np.array(unrelated) >= threshold).mean()) if unrelated else None,
    }
    p, n = np.array(positives), np.array(negatives)
    report["similarity"] = {
        "matching": {"min": p.min(), "p05": np.percentile(p, 5), "median": np.median(p), "max": p.max()},
        "other": {"median": np.median(n), "p95": np.percentile(n, 95), "p99": np.percentile(n, 99), "max": n.max()},
    }

    print(f"dimension {report['dimension']}, {report['per_image_ms']:.0f} ms an image, "
          f"{report['per_query_ms']:.0f} ms a query, {args.threads} thread(s)")
    for language, r in report["languages"].items():
        print(f"  {language}: recall@1 {r['recall@1']:.0%}  recall@5 {r['recall@5']:.0%}")
        for miss in r["misses"]:
            print(f"      miss: {miss}")
    s = report["similarity"]
    print("  matching pairs: min {min:.3f}  p05 {p05:.3f}  median {median:.3f}  max {max:.3f}".format(**s["matching"]))
    print("  other pairs:    median {median:.3f}  p95 {p95:.3f}  p99 {p99:.3f}  max {max:.3f}".format(**s["other"]))
    t = report["threshold"]
    print(f"  threshold {t['value']:.3f}: keeps {t['matching_kept']:.0%} of matching pairs, "
          f"lets {t['other_pairs_above']:.2%} of other pairs through"
          + (f", {t['unrelated_queries_with_any_result']:.0%} of unrelated queries answer anything"
             if unrelated else ""))
    if unrelated:
        print("  unrelated queries, best score: " + " ".join(f"{u:.3f}" for u in unrelated))
    if args.json:
        json.dump(report, open(args.json, "w"), indent=1, default=float)


if __name__ == "__main__":
    main()
