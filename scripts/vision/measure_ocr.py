#!/usr/bin/env python3
"""Measures how well an OCR model pair reads the text fixtures.

For re-measuring only. Nothing in the build runs this, and nothing in Mole
imports it: it exists so the numbers in the ADR that chose the models
(docs/adr/0108-...) can be produced again, and so a candidate model can be held
against the same fixtures before anybody changes the manifest. Python is allowed
here and nowhere else in the repository. See README.md beside this file.

The pipeline is the one Mole runs in C++ (src/modules/vision), step for step,
so that what is measured here is what ships:

  detection   the image as BGR, scaled, sides rounded to a multiple of 32,
              normalised with the ImageNet mean and deviation in BGR order,
              into the detection model; its probability map thresholded
  boxes       connected components of the thresholded map, each taken as a
              rectangle along its own principal axis (from the component's
              second moments) -- no OpenCV -- scored by the mean probability of
              its pixels, and grown by area * unclip / perimeter on every side;
              --boxes axis measures plain axis-aligned rectangles instead
  recognition each box cut from the full-size image along its axis (an affine
              sample, bilinear), scaled to 48 pixels
              high, at least 320 wide, normalised to [-1, 1], into the
              recognition model; greedy CTC decoding against the dictionary
  order       lines in bands from top to bottom, left to right within a band

Usage:
  measure_ocr.py --det DET.onnx --rec REC.onnx --dict REC.yml FIXTURES_DIR
"""

import argparse
import glob
import json
import math
import os
import time
import unicodedata

import numpy as np
import onnxruntime as ort
import yaml
from PIL import Image
from scipy import ndimage

MEAN = np.array([0.485, 0.456, 0.406], dtype=np.float32)
STD = np.array([0.229, 0.224, 0.225], dtype=np.float32)


def session(path, threads):
    options = ort.SessionOptions()
    options.intra_op_num_threads = threads
    options.inter_op_num_threads = 1
    options.log_severity_level = 3
    return ort.InferenceSession(path, options, providers=["CPUExecutionProvider"])


def detection_input(bgr, scale_rule, limit):
    h, w = bgr.shape[:2]
    if scale_rule == "long":
        ratio = limit / max(h, w)
    else:  # "native": as it is, unless a side passes the ceiling
        ratio = min(1.0, limit / max(h, w))
    nh = max(32, int(round(h * ratio / 32)) * 32)
    nw = max(32, int(round(w * ratio / 32)) * 32)
    resized = np.asarray(Image.fromarray(bgr[:, :, ::-1]).resize((nw, nh), Image.BILINEAR))[:, :, ::-1]
    x = (resized.astype(np.float32) / 255.0 - MEAN) / STD
    return x.transpose(2, 0, 1)[None].copy(), nh / h, nw / w


def boxes_from_map(prob, threshold=0.3, box_threshold=0.6, unclip=1.5, min_size=3):
    labels, count = ndimage.label(prob > threshold, structure=np.ones((3, 3)))
    boxes = []
    for index, found in enumerate(ndimage.find_objects(labels), start=1):
        if found is None:
            continue
        ys, xs = found
        y0, y1, x0, x1 = ys.start, ys.stop, xs.start, xs.stop
        w, h = x1 - x0, y1 - y0
        if min(w, h) < min_size:
            continue
        mask = labels[ys, xs] == index
        score = float(prob[ys, xs][mask].mean())
        if score < box_threshold:
            continue
        grow = (w * h) * unclip / (2 * (w + h))
        boxes.append((x0 - grow, y0 - grow, x1 + grow, y1 + grow, score))
    return boxes


def oriented_boxes_from_map(prob, threshold=0.3, box_threshold=0.6, unclip=1.5, min_size=3):
    """The same components, each taken as a rectangle along its own principal
    axis rather than the image's: the axis comes from the component's second
    moments, and the extent from projecting its pixels onto that axis and the one
    across it. Still no OpenCV -- a mean, a 2 x 2 covariance and two projections.
    Answers (centre_x, centre_y, ux, uy, half_w, half_h, score) in map pixels."""
    labels, count = ndimage.label(prob > threshold, structure=np.ones((3, 3)))
    out = []
    for index, found in enumerate(ndimage.find_objects(labels), start=1):
        if found is None:
            continue
        ys, xs = np.nonzero(labels[found] == index)
        if len(xs) < min_size * min_size:
            continue
        score = float(prob[found][ys, xs].mean())
        if score < box_threshold:
            continue
        xs = xs + found[1].start + 0.5
        ys = ys + found[0].start + 0.5
        cx, cy = xs.mean(), ys.mean()
        cov = np.cov(np.stack([xs - cx, ys - cy]))
        angle = 0.5 * math.atan2(2 * cov[0, 1], cov[0, 0] - cov[1, 1])
        ux, uy = math.cos(angle), math.sin(angle)
        a = (xs - cx) * ux + (ys - cy) * uy
        b = -(xs - cx) * uy + (ys - cy) * ux
        a0, a1, b0, b1 = a.min() - 0.5, a.max() + 0.5, b.min() - 0.5, b.max() + 0.5
        w, h = a1 - a0, b1 - b0
        if min(w, h) < min_size:
            continue
        grow = (w * h) * unclip / (2 * (w + h))
        mx, my = (a0 + a1) / 2, (b0 + b1) / 2
        out.append((cx + mx * ux - my * uy, cy + mx * uy + my * ux, ux, uy, w / 2 + grow, h / 2 + grow, score))
    return out


def detect_oriented(det, bgr, scale_rule, limit):
    x, sy, sx = detection_input(bgr, scale_rule, limit)
    prob = det.run(None, {"x": x})[0][0, 0]
    out = []
    for cx, cy, ux, uy, hw, hh, score in oriented_boxes_from_map(prob):
        # Back to the picture's pixels. The two scales differ by at most the
        # rounding to 32, so the axis is carried over as it is.
        out.append((cx / sx, cy / sy, ux, uy, hw / sx, hh / sy, score))
    return out


def detect_oriented_tiled(det, bgr, scale_rule, limit):
    """Tiles as detect_tiled does, for the oriented rectangles."""
    h, w = bgr.shape[:2]
    if h <= 2 * w:
        return detect_oriented(det, bgr, scale_rule, limit)
    tile, overlap = w, w // 4
    boxes, top = [], 0
    while True:
        bottom = min(h, top + tile)
        owned_from = 0 if top == 0 else top + overlap // 2
        owned_to = h if bottom == h else bottom - overlap // 2
        for cx, cy, ux, uy, hw, hh, s in detect_oriented(det, bgr[top:bottom], scale_rule, limit):
            if owned_from <= top + cy < owned_to:
                boxes.append((cx, cy + top, ux, uy, hw, hh, s))
        if bottom == h:
            break
        top = bottom - overlap
    return boxes


def detect(det, bgr, scale_rule, limit):
    x, sy, sx = detection_input(bgr, scale_rule, limit)
    prob = det.run(None, {"x": x})[0][0, 0]
    h, w = bgr.shape[:2]
    out = []
    for x0, y0, x1, y1, score in boxes_from_map(prob):
        x0, x1 = max(0, x0 / sx), min(w, x1 / sx)
        y0, y1 = max(0, y0 / sy), min(h, y1 / sy)
        if x1 - x0 >= 4 and y1 - y0 >= 4:
            out.append((x0, y0, x1, y1, score))
    return out


def detect_tiled(det, bgr, scale_rule, limit):
    """A picture more than twice as tall as it is wide is read in overlapping
    square-ish tiles, so a scrolled capture is not shrunk until its text cannot
    be read. A box belongs to the tile whose owned band holds its centre."""
    h, w = bgr.shape[:2]
    if h <= 2 * w:
        return detect(det, bgr, scale_rule, limit)
    tile, overlap = w, w // 4
    boxes, top = [], 0
    while True:
        bottom = min(h, top + tile)
        owned_from = 0 if top == 0 else top + overlap // 2
        owned_to = h if bottom == h else bottom - overlap // 2
        for x0, y0, x1, y1, s in detect(det, bgr[top:bottom], scale_rule, limit):
            centre = top + (y0 + y1) / 2
            if owned_from <= centre < owned_to:
                boxes.append((x0, y0 + top, x1, y1 + top, s))
        if bottom == h:
            break
        top = bottom - overlap
    return boxes


def recognise(rec, characters, bgr, box):
    x0, y0, x1, y1 = (int(round(v)) for v in box[:4])
    crop = bgr[y0:y1, x0:x1]
    h, w = crop.shape[:2]
    if h == 0 or w == 0:
        return "", 0.0
    if h >= 1.5 * w:  # vertical text, as Paddle does: turned to read across
        crop = np.rot90(crop)
        h, w = crop.shape[:2]
    rw = max(1, int(math.ceil(48 * w / h)))
    width = max(320, rw)
    resized = np.asarray(Image.fromarray(crop[:, :, ::-1]).resize((rw, 48), Image.BILINEAR))[:, :, ::-1]
    x = np.zeros((3, 48, width), dtype=np.float32)
    x[:, :, :rw] = ((resized.astype(np.float32) / 255.0 - 0.5) / 0.5).transpose(2, 0, 1)
    probs = rec.run(None, {"x": x[None]})[0][0]
    best = probs.argmax(axis=1)
    text, confidences, previous = [], [], -1
    for t, k in enumerate(best):
        if k != previous and k != 0:
            text.append(characters[k])
            confidences.append(probs[t, k])
        previous = k
    return "".join(text), float(np.mean(confidences)) if confidences else 0.0


def recognise_oriented(rec, characters, bgr, box):
    cx, cy, ux, uy, hw, hh = box[:6]
    if hh > hw:  # taller than wide: read across the long side, as Paddle does
        ux, uy, hw, hh = -uy, ux, hh, hw
    w, h = max(1, int(round(2 * hw))), max(1, int(round(2 * hh)))
    # Output pixel (x, y) is taken from centre + (x - w/2) u + (y - h/2) v.
    x0 = cx - hw * ux + hh * uy
    y0 = cy - hw * uy - hh * ux
    rgb = Image.fromarray(bgr[:, :, ::-1])
    crop = rgb.transform((w, h), Image.AFFINE, (ux, -uy, x0, uy, ux, y0), resample=Image.BILINEAR)
    crop = np.asarray(crop)[:, :, ::-1]
    return recognise(rec, characters, crop, (0, 0, w, h))


def oriented_bounds(box):
    cx, cy, ux, uy, hw, hh = box[:6]
    ex = abs(ux) * hw + abs(uy) * hh
    ey = abs(uy) * hw + abs(ux) * hh
    return (cx - ex, cy - ey, cx + ex, cy + ey)


def reading_order(lines):
    """Bands top to bottom: a line joins the band while its centre is inside the
    band's first line. Within a band, left to right."""
    lines = sorted(lines, key=lambda l: (l[1] + l[3]) / 2)
    bands = []
    for line in lines:
        centre = (line[1] + line[3]) / 2
        if bands and bands[-1][0][1] <= centre <= bands[-1][0][3]:
            bands[-1].append(line)
        else:
            bands.append([line])
    return [l for band in bands for l in sorted(band, key=lambda l: l[0])]


def levenshtein(a, b):
    previous = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        current = [i]
        for j, cb in enumerate(b, 1):
            current.append(min(previous[j] + 1, current[j - 1] + 1, previous[j - 1] + (ca != cb)))
        previous = current
    return previous[-1]


def flat(text):
    return " ".join(text.split())


def fold(text):
    return "".join(c for c in unicodedata.normalize("NFD", text.replace("ł", "l").replace("Ł", "L"))
                   if unicodedata.category(c) != "Mn")


def words(text):
    return {w.strip(".,:;!?—()%\"'").lower() for w in text.split()} - {""}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--det", required=True)
    parser.add_argument("--rec", required=True)
    parser.add_argument("--dict", required=True, help="the recognition model's inference.yml")
    parser.add_argument("--scale", choices=["long", "native"], default="native")
    parser.add_argument("--limit", type=int, default=4000)
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--min-confidence", type=float, default=0.5)
    parser.add_argument("--boxes", choices=["axis", "oriented"], default="axis",
                        help="axis-aligned rectangles, or rectangles along each component's own axis")
    parser.add_argument("--json", help="write the per-fixture results here")
    parser.add_argument("fixtures")
    args = parser.parse_args()

    characters = ["<blank>"] + yaml.safe_load(open(args.dict))["PostProcess"]["character_dict"] + [" "]
    det, rec = session(args.det, args.threads), session(args.rec, args.threads)

    results, totals = [], {"chars": 0, "errors": 0, "folded": 0, "words": 0, "found": 0, "seconds": 0.0}
    for path in sorted(glob.glob(os.path.join(args.fixtures, "*.png"))):
        truth = open(path[:-4] + ".txt", encoding="utf-8").read().strip()
        bgr = np.asarray(Image.open(path).convert("RGB"))[:, :, ::-1].copy()
        start = time.perf_counter()
        lines = []
        if args.boxes == "axis":
            for box in detect_tiled(det, bgr, args.scale, args.limit):
                text, confidence = recognise(rec, characters, bgr, box)
                if text.strip() and confidence >= args.min_confidence:
                    lines.append((*box[:4], text))
        else:
            for box in detect_oriented_tiled(det, bgr, args.scale, args.limit):
                text, confidence = recognise_oriented(rec, characters, bgr, box)
                if text.strip() and confidence >= args.min_confidence:
                    lines.append((*oriented_bounds(box), text))
        seconds = time.perf_counter() - start
        read = "\n".join(l[4] for l in reading_order(lines))
        errors = levenshtein(flat(truth), flat(read))
        folded = levenshtein(fold(flat(truth)), fold(flat(read)))
        expected, got = words(truth), words(read)
        found = len(expected & got)
        results.append({"fixture": os.path.basename(path), "cer": errors / len(flat(truth)),
                        "cer_folded": folded / len(flat(truth)), "word_recall": found / len(expected),
                        "seconds": seconds, "lines": len(lines), "read": read})
        for k, v in (("chars", len(flat(truth))), ("errors", errors), ("folded", folded),
                     ("words", len(expected)), ("found", found), ("seconds", seconds)):
            totals[k] += v
        print(f"{os.path.basename(path):28s} CER {errors / len(flat(truth)):6.2%}  "
              f"folded {folded / len(flat(truth)):6.2%}  words {found}/{len(expected)}  {seconds * 1000:7.0f} ms")
    print(f"{'ALL':28s} CER {totals['errors'] / totals['chars']:6.2%}  folded {totals['folded'] / totals['chars']:6.2%}"
          f"  words {totals['found']}/{totals['words']}  {totals['seconds'] / len(results) * 1000:7.0f} ms per image")
    if args.json:
        json.dump({"results": results, "totals": totals}, open(args.json, "w"), ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
