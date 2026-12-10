# Vision fixtures

Pictures with known answers, for the models that read the text in an image and
that find an image by what it shows. They were chosen and measured in MOLE-473,
and [ADR-0108](../../../docs/adr/0108-which-models-read-text-in-images-and-find-images-by-description.md)
records what they showed. MOLE-477's real-model tests read them when
`MOLE_TEST_MODELS` names a directory holding the models. The measuring scripts
are in `scripts/vision/`.

- **`text/`** holds screenshot-like pictures of Polish and English text, each a
  PNG beside a `.txt` with its exact text in reading order. They are rendered by
  `generate.cpp` rather than collected, so the ground truth is exact and the
  licence is the project's. `generate.sh` regrows them. Look at every picture
  before committing a regenerated set, because another machine's fonts produce
  other pixels.
- **`photos/`** holds twenty-five photographs under CC0 or in the public domain,
  with their sources in `SOURCES.md`. `queries.json` gives each one a
  description in Polish, English and German. `unrelated.json` holds descriptions
  of things in none of them, which is how the threshold for a result that is
  only noise is calibrated.

Keep the whole directory to a few megabytes: it is checked out by everyone.
