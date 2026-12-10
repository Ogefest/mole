# Measuring the vision models

These scripts produced the numbers in
[ADR-0108](../../docs/adr/0108-which-models-read-text-in-images-and-find-images-by-description.md),
and they are kept so the numbers can be produced again: when a model in
`models.json` is to be replaced, the candidate is measured here, on the same
fixtures, before the manifest changes.

**They are for re-measuring only.** Nothing in the build runs them and nothing in
Mole imports them. Python is allowed here and nowhere else in the repository:
Mole itself runs the models in C++ (`src/modules/vision`), with the pipelines these
scripts write out step for step, so that what is measured is what ships.

| Script | Answers |
|---|---|
| `measure_ocr.py` | Character error rate, words found and time per image for a detection and recognition pair, on `tests/data/vision/text`. `--boxes axis` measures axis-aligned rectangles instead of oriented ones. |
| `measure_tesseract.py` | The same scores for Tesseract, the yardstick. Needs `tesseract` with the `pol` and `eng` data on the `PATH`. |
| `measure_embedding.py` | recall@1 and recall@5 per language, time per image and per query, and the similarity of matching, other and unrelated pairs, on `tests/data/vision/photos`. It also gives the threshold that keeps 95% of real matches. |
| `check_gemma_tokenizer.py` | Whether the in-tree SentencePiece BPE (from `tokenizer.model` alone) gives the same ids as Hugging Face's `tokenizers`. |

## Running them

They need Python 3.11 or later and the packages in `requirements.txt`. The models
are not in the repository; download the files the ADR names, at the commits it
names, and pass their paths. For example:

```sh
python3 -m venv /tmp/vision && /tmp/vision/bin/pip install -r scripts/vision/requirements.txt
/tmp/vision/bin/python scripts/vision/measure_ocr.py --threads 4 \
    --det det.onnx --rec rec.onnx --dict rec.yml tests/data/vision/text
/tmp/vision/bin/python scripts/vision/measure_embedding.py --family siglip2 \
    --image vision.onnx --text text.onnx --tokenizer tokenizer.json tests/data/vision/photos
```

`measure_embedding.py` takes the `tokenizer.json` beside the model only for
convenience. Mole reads `tokenizer.model`, and `check_gemma_tokenizer.py` is what
shows that the two agree.
