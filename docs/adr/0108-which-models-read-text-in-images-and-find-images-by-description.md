# ADR-0108: Which models read text in images and find images by description

- **Date:** 2026-12-10
- **Status:** Accepted

## Context

The epic *Finding an image by what it shows or says* makes two things searchable
when a scan asks for them: the text in an image, read by OCR into a full-text
index, and what an image shows, as an embedding compared with a description typed
in any language. Both run on ONNX Runtime loaded at run time, so nothing has to be
installed on the system. Every later ticket in the epic runs a model, so the models
had to be chosen first, by measuring them.

Two questions, answered with numbers on images in this repository rather than from
model cards:

- which OCR models read Polish text off a screenshot well enough;
- which multilingual image-and-text embedding model finds a photograph from a query
  in Polish.

The constraints were fixed before measuring. Every model is under a permissive
licence, so anything non-commercial is out, which excludes jina-clip-v2. The
embedding model must take a Polish query, so English-only CLIP is out. Nothing may
need Python or a system package at run time, which makes the tokenizer of the text
half part of the choice. And PaddleOCR's own pipeline uses OpenCV for contours and
crops, which Mole will not take.

The author's own case set the bar: 2,268 screenshots, every sampled one a Polish
chat or list, and the query they want to work is *prezentacja wyniki*.

## The fixtures

They are in `tests/data/vision/`, about 1.8 MB, and stay there for MOLE-477's tests
and for anyone measuring again:

- **`text/`**: twelve screenshot-like PNGs rendered with QPainter by
  `text/generate.cpp`, each beside a `.txt` holding its exact ground truth. There
  are chat bubbles, slides with a title and bullets, dense paragraphs and a list,
  dark on light and light on dark, at 100% and 150% scale. Polish diacritics
  (ąćęłńóśźż) are in every one, the English ones included. `scroll-pl-light-100`
  is a scrolled capture 760 × 4200 pixels, the shape MOLE-478 cuts into tiles.
- **`photos/`**: twenty-five photographs from Wikimedia Commons under CC0 or in
  the public domain, 512 pixels on the long side. Their sources and licences are
  in `SOURCES.md`. `queries.json` gives each photograph a description in Polish,
  English and German, written to describe what is actually in the picture.
  `unrelated.json` holds eighteen descriptions of things in none of them, used to
  calibrate the threshold.

The measuring scripts are in `scripts/vision/` and are not part of the build.
`measure_ocr.py` and `measure_embedding.py` implement the pipelines below step
for step, so what they measure is what Mole ships. All times were taken on one
desktop CPU, a 20-thread x86-64, with ONNX Runtime 1.32.

## Decision

### Reading text: PaddleOCR PP-OCRv5, mobile detection, Latin recognition

| File in the store | Source, pinned | Size | SHA-256 |
|---|---|---|---|
| `det.onnx` | [`PaddlePaddle/PP-OCRv5_mobile_det_onnx@e6f4fa8…/inference.onnx`](https://huggingface.co/PaddlePaddle/PP-OCRv5_mobile_det_onnx/resolve/e6f4fa85f00e168c862bc462aebca69eef9b3d3d/inference.onnx) | 4,826,518 | `a431985659dc921974177a95adcfbb90fd9e51989a5e04d70d0b75f597b6e61d` |
| `rec.onnx` | [`PaddlePaddle/latin_PP-OCRv5_mobile_rec_onnx@89d3a50…/inference.onnx`](https://huggingface.co/PaddlePaddle/latin_PP-OCRv5_mobile_rec_onnx/resolve/89d3a50e2c27e2e7cceeab0e944c25c807d5db4f/inference.onnx) | 8,042,023 | `7888113072263cb471b93f66dd5e2ad70548dc526fa1ace760d0d973dd121498` |
| `rec.yml` | [`PaddlePaddle/latin_PP-OCRv5_mobile_rec_onnx@89d3a50…/inference.yml`](https://huggingface.co/PaddlePaddle/latin_PP-OCRv5_mobile_rec_onnx/resolve/89d3a50e2c27e2e7cceeab0e944c25c807d5db4f/inference.yml) | 6,817 | `0bbe984570f597af3638e50bdf2e8276f3ab26a61966096538b3b0d1849f5c84` |

The total is 12.9 MB, under Apache-2.0, and these are PaddlePaddle's own ONNX
exports, so nothing had to be converted. The manifest's family is `ppocr`.

### Finding an image: SigLIP 2, base, patch 16, 224, in half precision

| File in the store | Source, pinned | Size | SHA-256 |
|---|---|---|---|
| `vision.onnx` | [`onnx-community/siglip2-base-patch16-224-ONNX@dedd1e3…/onnx/vision_model_fp16.onnx`](https://huggingface.co/onnx-community/siglip2-base-patch16-224-ONNX/resolve/dedd1e35000301332db9d8d769b3c0f9d5af72ad/onnx/vision_model_fp16.onnx) | 186,039,516 | `a1959f7bd3993a607e48839f6d01e25b876fe76afda301b028b78eef68aabd95` |
| `text.onnx` | [`onnx-community/siglip2-base-patch16-224-ONNX@dedd1e3…/onnx/text_model_fp16.onnx`](https://huggingface.co/onnx-community/siglip2-base-patch16-224-ONNX/resolve/dedd1e35000301332db9d8d769b3c0f9d5af72ad/onnx/text_model_fp16.onnx) | 564,862,230 | `711da56ada0a4aa11c7dd3320df741081a3cae4f0ae1b5e5c6d5b294738d0eb0` |
| `tokenizer.model` | [`onnx-community/siglip2-base-patch16-224-ONNX@dedd1e3…/tokenizer.model`](https://huggingface.co/onnx-community/siglip2-base-patch16-224-ONNX/resolve/dedd1e35000301332db9d8d769b3c0f9d5af72ad/tokenizer.model) | 4,241,003 | `61a7b147390c64585d6c3543dd6fc636906c9af3865a5548f27f31aee1d4c8e2` |

The total is 755 MB, under Apache-2.0 (Google's SigLIP 2 converted by
onnx-community; pinned, so the bytes cannot change under the hash). The manifest's
family is `siglip2`. The embedding has 768 dimensions.

**The threshold below which a `shows:` result is noise is a cosine similarity of
0.08.**

### The OCR pipeline, without OpenCV

Text is detected as **oriented rectangles from each component's second moments,
not axis-aligned boxes.** The ticket expected axis-aligned boxes to be enough and
asked what rotated text would lose. Measured, they lose nearly everything: at a
tilt of 3° a line's axis-aligned box takes in parts of the lines above and below
it, and the reading falls apart. A rectangle along each component's own axis costs
a mean, a 2 × 2 covariance and two projections, still no OpenCV, and it reads
tilted text as well as straight. See *Rotated text* below.

## Parameters

Everything a C++ implementation needs, so that nobody working on MOLE-477, MOLE-478
or MOLE-481 has to read a model card. The manifest carries the numbers in each
entry's `parameters` block (MOLE-475); the rules are code.

### `ppocr`: detection

- **Input `x`**: float32, `[1, 3, H, W]`, BGR channel order.
- **Size**: the image at its own size, scaled down only if a side passes 4,000,
  then each side rounded to the nearest multiple of 32 (at least 32), with bilinear
  scaling. Scaling the long side to 960 as Paddle's training config does was
  measured as well. It is worse on the tall capture (CER 0.44% against 0.29%) and
  no faster.
- **Normalisation**: `(v / 255 − mean) / std` per channel, with mean `0.485, 0.456,
  0.406` and std `0.229, 0.224, 0.225`, applied to B, G, R in that order. This is
  Paddle's convention (the ImageNet RGB values over a BGR image) and is reproduced
  exactly.
- **Output** `fetch_name_0`: `[1, 1, H, W]`, a probability per pixel.
- **Boxes**: threshold the map at **0.3**, then take connected components with
  8-connectivity. For each component:
  - its score is the mean probability over its pixels, and it is dropped below
    **0.6**;
  - its axis is the principal axis of its pixel coordinates,
    `θ = ½ atan2(2 cov_xy, cov_xx − cov_yy)`, with `u = (cos θ, sin θ)` and
    `v = (−sin θ, cos θ)`;
  - its extent is the minimum and maximum of the pixels projected on `u` and `v`,
    widened by half a pixel each way;
  - it is dropped if either side is under **3** pixels;
  - it is grown on every side by `w · h · 1.5 / (2 (w + h))` (Paddle's
    `unclip_ratio` 1.5 applied to the rectangle's own area and perimeter).
  - The centre and half-extents are then scaled back to the image by the two
    resize ratios.
- **Tiles**: a picture more than twice as tall as it is wide is cut into tiles as
  tall as it is wide, overlapping by a quarter of the width. A box belongs to the
  tile whose owned band holds its centre: the tile less half the overlap at each
  inner edge.

### `ppocr`: recognition

- **Crop**: the rectangle is cut from the full-size image along its axis with an
  affine bilinear sample. Output pixel `(x, y)` comes from
  `corner + x·u + y·v`, with the corner at `centre − half_w·u − half_h·v`. A
  rectangle taller than wide is read across its long side: swap the axes,
  `u ← (−u_y, u_x)`.
- **Input `x`**: float32, `[1, 3, 48, W]`, BGR. The crop is scaled to 48 pixels
  high at its own aspect, `w' = ceil(48 · w / h)`, and `W = max(320, w')`.
  Normalisation is `(v / 255 − 0.5) / 0.5`. Columns past `w'` are zero.
- **Output** `fetch_name_0`: `[1, T, 838]`, probabilities.
- **Decoding**: greedy CTC. Take the argmax per step, collapse repeats and drop
  class 0 (blank). Class `k` for 1 ≤ k ≤ 836 is the `k`-th dictionary entry, and
  class 837 is a space. A line's confidence is the mean of the kept steps'
  maxima, and a line under **0.5** is dropped.
- **The dictionary** is the `character_dict` list in `rec.yml`. That is a YAML
  file, read without a YAML library by a rule checked against a real parser:
  - find the line whose trimmed text is `character_dict:`;
  - every following line that starts with two spaces, a dash and a space is
    one entry, and the first line that does not ends the list;
  - an entry wrapped in single quotes is unquoted, with `''` standing for `'`.

  All 836 entries are one code point each, and the reader should refuse a
  dictionary where one is not. Every Polish letter is in it.
- **Reading order**: lines sorted by the vertical centre of their bounds. A line
  joins the current band while its centre lies within the band's first line,
  and within a band lines go left to right.

### `siglip2`: images

- **Input `pixel_values`**: float32, `[1, 3, 224, 224]`, RGB, the whole image
  scaled to 224 × 224 without cropping (bilinear), normalised
  `(v / 255 − 0.5) / 0.5`.
- **Output** `pooler_output`: `[1, 768]`, normalised to unit length by Mole.

### `siglip2`: text, and its tokenizer

- **Input `input_ids`**: int64, `[1, 64]`. **Output** `pooler_output`: `[1, 768]`,
  normalised to unit length.
- **Tokenizer**: SentencePiece BPE from `tokenizer.model`, written in tree. There
  is no tokenizer library and no `tokenizer.json`, which is 34 MB and 580,604
  merges.
  - `tokenizer.model` is a protobuf. Field 1 repeats a message whose field 1 is
    the piece (string), field 2 its score (float) and field 3 its type (1
    normal, 2 unknown, 3 control, 4 user-defined, 6 byte). Reading it takes a
    varint reader and nothing else.
  - Lowercase the text, since SigLIP 2 was trained on lowercased text, and
    replace each space with `▁` (U+2581). No prefix is added.
  - Split into code points. One that is not a normal or user-defined piece
    becomes the byte pieces `<0xNN>` of its UTF-8.
  - Repeatedly merge the adjacent pair whose concatenation is a normal or
    user-defined piece with the highest score. On a tie the leftmost wins, and it
    stops when no pair merges.
  - Map to ids, keep at most 63, append `<eos>` (id 1), and pad with `<pad>`
    (id 0) to 64.

  `scripts/vision/check_gemma_tokenizer.py` holds exactly this algorithm against
  Hugging Face's `tokenizers` on the fixtures' 75 queries and 13 awkward strings
  (empty, 200 characters, emoji, CJK, German ß, doubled spaces). All 88 tokenise
  identically.
- **Similarity**: the dot product of the two unit vectors. Do not apply the
  model's logit scale and bias: they change the scale and not the order, and the
  threshold below is in cosine.

## The measurements

### OCR, on the twelve text fixtures

CER is the edit distance between the ground truth and the reading, with
whitespace collapsed, over the length of the ground truth. *Folded* is the same
with diacritics removed, which is what a search with `remove_diacritics 2`
(MOLE-474) sees. *Words* is how many distinct words of the ground truth were read
exactly. Times are per image: the median over the eleven screen-sized fixtures,
then the tall capture.

| Detection | Boxes | CER | Folded | Words | 1 thread | 4 threads | Tall capture, 4 threads | Size |
|---|---|---|---|---|---|---|---|---|
| **mobile** | **oriented** | **0.21%** | **0.02%** | **586 / 593** | **537 ms** | **221 ms** | **2.2 s** | **12.9 MB** |
| mobile | axis-aligned | 0.24% | 0.03% | 584 / 593 | 538 ms | 197 ms | 1.4 s | 12.9 MB |
| mobile | axis-aligned, long side 960 | 0.27% | 0.09% | 583 / 593 | — | — | — | 12.9 MB |
| server | oriented | 0.21% | 0.02% | 586 / 593 | — | 2,267 ms (mean) | — | 96 MB |
| server | axis-aligned | 0.22% | 0.05% | 585 / 593 | 4,345 ms | — | 36 s (1 thread) | 96 MB |

With the chosen pair, eleven of the twelve errors are a diacritic read as its
neighbour: `Ź` as `Ż` ten times and `ł` as `l` once. The twelfth is a drawn
bullet read as `•`. Folded, it makes one error in 5,837 characters. The
server detector is seven to ten times slower and seven times larger for no
measurable gain on screenshots.

**A rough cost for the author's folder.** 2,268 screenshots at about 220 ms each
on four threads come to roughly eight minutes the first time.

### Rotated text

The same two fixtures were rotated and read with the chosen pair:

| Tilt | Axis-aligned boxes | Oriented boxes |
|---|---|---|
| 0° | 0.20%, 0.37% | 0.00%, 0.37% |
| 3° | 100%, 82% | 0.00%, 0.74% |
| 8° | 100%, 99% | 0.20%, 0.37% |
| 15° | 100%, 100% | 0.20%, 0.37% |
| 30° | 100%, 100% | 0.20%, 0.37% |

At 45° oriented boxes still read 59 of 60 words, but the reading order breaks
(CER 77%). At 90° they read 41 of 60, and upside down nothing.

**What remains a limitation, and the guide says so (MOLE-482).** Text upside
down or at a right angle is read poorly or not at all; Paddle answers that with a
separate orientation classifier, which is not taken here. Curved text, and lines
so close that their components touch, are read as one box and come out
garbled.

### Image search, on the twenty-five photographs

recall@k is the share of queries whose own photograph is ranked within the first
k of the twenty-five. Times are per image and per query on one thread, with four
threads in brackets.

| Model | Precision | pl r@1 / r@5 | en r@1 / r@5 | de r@1 / r@5 | Image | Query | Size |
|---|---|---|---|---|---|---|---|
| **SigLIP 2 base 16/224** | **fp16** | **100% / 100%** | **100% / 100%** | **100% / 100%** | **281 ms (80)** | **94 ms (29)** | **755 MB** |
| SigLIP 2 base 16/224 | fp32 | 100% / 100% | 100% / 100% | 100% / 100% | 275 ms (76) | 92 ms (27) | 1,505 MB |
| SigLIP 2 base 16/224 | int8 | 72% / 92% | 100% / 100% | 88% / 100% | 208 ms (60) | 31 ms (11) | 382 MB |
| SigLIP 2, image int8, text fp32 | mixed | 96% / 100% | 100% / 100% | 100% / 100% | 207 ms | 91 ms | 1,228 MB |
| SigLIP 2, image fp32, text int8 | mixed | 76% / 92% | 100% / 100% | 96% / 100% | 273 ms | 30 ms | 659 MB |
| clip-ViT-B-32-multilingual-v1 + CLIP ViT-B/32 | fp32 | 96% / 100% | 100% / 100% | 96% / 100% | 78 ms (25) | 12 ms (5) | 893 MB |
| clip-ViT-B-32-multilingual-v1 + CLIP ViT-B/32 | int8 | 92% / 100% | 100% / 100% | 96% / 100% | 53 ms | 6 ms | 227 MB |

How far apart answers and noise are, in cosine:

| Model | Matching pairs: min, 5th percentile | Other pairs: 99th percentile, max | Unrelated queries' best |
|---|---|---|---|
| SigLIP 2 fp16 | 0.086, 0.101 | 0.051, 0.091 | 0.068 |
| multilingual CLIP fp32 | 0.235, 0.256 | 0.249, 0.274 | 0.233 |
| multilingual CLIP int8 | 0.245, 0.251 | 0.251, 0.274 | 0.251 |

**The threshold.** At a cosine of 0.08, SigLIP 2 keeps every matching pair (75 of
75) and lets 3 of 1,800 other pairs through. No unrelated query (best 0.068)
returns anything. That is the value in the manifest. At 0.07 it lets 6 through,
and at 0.09 it starts losing real matches (96% kept).

## Reason

**Why SigLIP 2 and not the multilingual CLIP, which is three times faster and a
third of the size.** On recall@5 the two tie at 100%; twenty-five photographs are
too few to separate them there. The tie-breaker is the property `shows:` actually
depends on, which is whether a threshold can tell an answer from noise. For
SigLIP 2 the noise sits below 0.068 and every real match above 0.086. For the
multilingual CLIP the best score of a description matching nothing (0.251) is
higher than a twentieth of the real matches (0.256), so any threshold either
hides real answers or shows noise as if it were one. MOLE-481 promises *Nothing
looked enough like that* rather than the least bad photographs, and only SigLIP 2
can keep that promise. It also ranks first in all three languages (recall@1 100%
against 92–96%).

**Why half precision.** It measured identical to fp32, every recall and every
similarity to the third decimal, at half the download. int8 was rejected on the
numbers: quantising the text half drops Polish recall@1 to 72–76%. That is the
language this is for.

**Why not jina-clip-v2.** It is under a non-commercial licence, ruled out before
measuring. **Why not English CLIP** (Xenova/clip-vit-base-patch32 alone): it
cannot take a Polish query, which is the whole point of `shows:`.

**Why the tokenizer is in tree and from `tokenizer.model`.** The other routes
were:
- onnxruntime-extensions, which folds a SentencePiece op into the graph. It
  would be a second native library to build for three platforms and bundle.
- The 34 MB `tokenizer.json`, with 580,604 merges to parse on every session.

Score-ordered BPE over `tokenizer.model` is about a hundred and fifty lines
including the protobuf reader, and is checked identical on 88 strings. The
multilingual CLIP's WordPiece would have been simpler still, but that does not
outweigh the threshold.

**Why PaddleOCR's mobile pair, and why oriented boxes.** It reads the fixtures at
CER 0.21% (0.02% folded) in about a fifth of a second on four threads, from 13 MB.
The server detector buys nothing on screenshots at nine times the cost. Oriented
rectangles from moments cost nothing measurable over axis-aligned boxes and turn
"tilted text is unreadable" into "tilted text up to 30° is read as well as
straight". A phone photograph of a page is always a few degrees off.

**Why Tesseract was only a yardstick.** It is a second engine, and it would be
either a system package or a three-platform build. ONNX Runtime runs both halves
of this epic. **The yardstick has not been run yet.** The measuring machine had
no Tesseract, and installing a system package was left to the author.
`scripts/vision/measure_tesseract.py` runs it over the same fixtures with the
same scores, and MOLE-473 stays open until its row is added below the OCR table.
Nothing above depends on it. A clearly better Tesseract reading of Polish would
be a reason to tell the author before the rest is built, not a reason to change
the engine.

## Consequences

- MOLE-475's manifest starts with these two entries, these URLs, sizes and hashes.
  The `parameters` blocks carry: for `ppocr`, the detection threshold, box
  threshold, unclip ratio, minimum box side, maximum side, recognition height
  and minimum width, and minimum confidence; for `siglip2`, the input size,
  text length, dimension and threshold.
- MOLE-477 implements two families, `ppocr` and `siglip2`, exactly as written
  above, plus a protobuf reader and a score-ordered BPE. With `MOLE_TEST_MODELS`
  set its real-model test must reproduce on the committed fixtures what was
  measured here: OCR CER at most 0.5% (0.21% measured; the margin is for Qt's
  scaling against Pillow's), and recall@5 100% with recall@1 at least 96% in
  each language.
- MOLE-479 states the cost from these numbers: 13 MB and about a fifth of a
  second an image for text; 755 MB and about a tenth of a second an image for
  image search, on four threads.
- MOLE-481 brute-forces 768-dimensional half-precision vectors. That is 1,536
  bytes an image, so 150 MB for 100,000 images. **Measured on 2026-12-10**: 100,000
  of them read out of the index and scored on one core of an i7-12700K in 0.49 s,
  the 500 best kept (`tst_ImageLike`, with `MOLE_MEASURE_IMAGE_SEARCH=1`, on a
  release build). The line past which a vector index such as sqlite-vec would be
  worth its cost was two seconds; that is about 400,000 images on this machine.
  The first measurement was 10.5 s for 10,000, because the join to each file
  walked its volume; MOLE-484 fixed that, and without it no vector index would
  have helped.
- The model halves are downloaded from Hugging Face at pinned commits. Moving a
  model is a commit to the manifest (ADR to come with MOLE-475), not a release.
