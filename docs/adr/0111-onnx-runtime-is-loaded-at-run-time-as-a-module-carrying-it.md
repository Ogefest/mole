# ADR-0111: ONNX Runtime runs the models, in a module that carries it

- **Date:** 2026-12-10
- **Status:** Accepted

## Context

Reading text in images and finding images by description run neural network models:
- PaddleOCR's detection and recognition pair;
- SigLIP 2's image and text towers.

[ADR-0108](0108-which-models-read-text-in-images-and-find-images-by-description.md)
chose them and wrote down every parameter. The author's requirement for the epic
is that neither feature needs anything installed on the system. Mole must also
start, and do everything else, on a machine or in a build where the models cannot
run.

Four facts shaped the answer:

- **Both families ship as ONNX graphs**, and ONNX Runtime runs both. One runtime
  for both halves of the epic was a requirement from the start; Tesseract was set
  aside for being a second engine.
- **No distribution the `.deb` is for packages a usable ONNX Runtime**, and the
  `.rpm`'s Fedora does not package the version the measurements were taken with.
- **Microsoft's prebuilt Linux release depends on glibc 2.28 and libstdc++ and
  nothing else.** Checked on 1.32.0: its NEEDED entries are libc, libm, libdl,
  librt, libpthread, libstdc++ and libgcc_s, and the newest symbol versions it asks
  for are GLIBC_2.28 and GLIBCXX_3.4.22. Every distribution Mole runs on has both,
  the AppImage's AlmaLinux 9 floor included.
- [ADR-0106](0106-parquet-is-a-module-loaded-at-run-time.md) already gave Parquet
  the shape of a module loaded at run time, for the same "present or absent, never
  broken" property.

## Decision

**The models run in `mole-vision.so`** (`src/modules/vision`), a module the
application loads at run time. It links ONNX Runtime and Qt Core and Gui and
nothing of Mole's. Its boundary, `sdk/VisionModule.h`, carries only Qt value types
and four C functions:
- the interface version;
- the Qt version it was built against;
- the ONNX Runtime version;
- `open(entry, directory, threads)`, which answers a `VisionSession` with
  `readText()`, `embedImage()` and `embedText()`.

Pixels and strings go in, text and vectors come out. The host decodes every image
through QImageReader, so the module never parses a file and every format the
application can show can be read.

**The boundary and its loader are in the SDK, not in core**, which is where the
ticket put them. The boundary carries a `QImage`, which is QtGui, and core links
QtCore and QtSql only. The SDK already links QtGui and already holds
`ScanReaders.cpp`, where MOLE-478 builds the scan's reader from this module.
`visionModule::current()` follows `parquetModule::current()` line for line:
- it is located once, beside the executable or in `<prefix>/<libdir>/mole/modules`;
- every symbol is resolved up front;
- a module speaking another interface version, or built against a newer Qt, is
  refused;
- the reason is written once to the session log (`mole.model`) and shown by
  `mole --plugins`, never in a dialog.

**ONNX Runtime is carried, not asked for.** `scripts/fetch-onnxruntime.sh`
fetches Microsoft's release, pinned to 1.32.0 with the SHA-256 GitHub publishes
for each asset, into `build/onnxruntime`. `cmake/FindOnnxRuntime.cmake` finds it
there, through `mole_optional_dependency()`. It does not use the release's own
`onnxruntimeConfig.cmake`, which names `lib64` and `include/onnxruntime`, and the
archive has neither. Without the runtime the module is simply not built, and
configure says so in the summary line the release reads.

With the runtime:
- `libonnxruntime.so.1.32.0` and its soname link are installed beside the module.
- The module has an RPATH of `$ORIGIN` and nothing else. The build tree uses the
  same RPATH (`BUILD_WITH_INSTALL_RPATH`), so the tests that load it prove what an
  install does.
- Nothing on the system sees the library, and the library sees nothing but glibc
  and libstdc++.
- ONNX Runtime's `LICENSE` and `ThirdPartyNotices.txt` are installed under
  `share/doc/mole/onnxruntime`. It vendors protobuf, Eigen, abseil and more, and
  its licence asks for its notices to travel with it.

**The family code is in the module, one file per family**: `Ppocr.cpp` and
`Siglip2.cpp`, over `OrtModel.cpp`, the one file holding an ONNX Runtime type.
Everything that needs no runtime is a static library of its own,
`mole_vision_algorithms`:
- connected components into oriented rectangles;
- cutting a line out along its axis;
- tiles and reading order;
- the dictionary and CTC;
- the SentencePiece tokenizer and its protobuf reader;
- images into tensors.

`tst_VisionAlgorithms` holds those to known answers on every build, with or
without ONNX Runtime. A family the module does not implement answers "this build
cannot use a model of family X", which is what a manifest entry from a later Mole
produces.

**Threads.** A session gets an intra-op thread count, by default half the cores,
at least one and at most four. Nothing in the module is called from the thread
that draws the window.

**In every artefact.** The `.deb`, the `.rpm`, the tarball and the AppImage carry
the module and the runtime in `<libdir>/mole/modules`:
- every artefact target in the Makefile runs `make onnxruntime` first;
- the `.rpm` and AppImage containers see the copy through the source tree they
  mount;
- `make-bundle.sh` counts a library beside the object that needs it as present,
  so the runtime is not copied a second time into `usr/lib`;
- the release workflow installs the packages and starts the AppImage, and asks
  each for `vision: module loaded, ONNX Runtime`.

## Reason

**Why ONNX Runtime.** Both families are published as ONNX graphs, by PaddlePaddle
and by onnx-community, so nothing had to be converted. It is MIT-licensed. Its CPU
kernels are what ADR-0108's numbers were measured with, through the Python package
of the same version. The C++ module reproduces those numbers on the committed
fixtures:

| | Python | C++ |
|---|---|---|
| OCR character error rate | 0.21% | 0.19% |
| Image search recall@1, pl/en/de | 100% | 100% |
| Image search recall@5, pl/en/de | 100% | 100% |
| Matching pairs at or above the threshold | 75 of 75 | 75 of 75 |

The tokenizer gives ids identical to Hugging Face's on all 80 test strings.

**Why a module and not a library the application links.** Linked, the
application would need the runtime to start: a build without it would not run at
all, and a damaged install would be an application that does not open. As a
module, vision is something a Mole finds or does not find, which is ADR-0106's
reasoning unchanged.

**Why carry the runtime rather than ask for it, the opposite of Parquet.**
Parquet asks for Arrow because Arrow's ABI moves with every major version and a
distribution's copy is the only one that fits its system. ONNX Runtime's prebuilt
library needs only glibc 2.28 and libstdc++, so a copy carried beside the module
fits every system Mole runs on. No distribution offers one to ask for.

**Alternatives considered:**
- **Building ONNX Runtime from source**: an hour of build per artefact and a
  toolchain of its own, for a library that publishes builds of every release.
  Rejected while the prebuilt release meets the glibc floor. If a release ever
  stops meeting it, building from source is the fallback.
- **onnxruntime-extensions** for the tokenizer: a second native library to fetch
  and carry. ADR-0108 put the tokenizer in tree instead.
- **OpenCV** for the OCR post-processing: refused from the start. ADR-0108 found
  that oriented rectangles from a component's moments need nothing it provides.
- **Another runtime** (ncnn, TFLite, a hand-written forward pass): each would mean
  converting the models, and then re-measuring them.

**Why the boundary is in the SDK.** A boundary that carried raw pixel buffers
instead of `QImage` could live in core. It would also need a second decode path
for every image format Qt plugins add, which is the thing the ticket wanted to
avoid by keeping decoding in the host.

## Consequences

- Every artefact grows by the runtime: 34 MB on disk, about 13 MB compressed. The
  module adds 5 MB.
- macOS and Windows are not built with the module yet. The fetch script answers
  "skipped" there, and `mole --plugins` says vision is not available. Porting means
  pinning the release for each platform and a module suffix other than `.so`.
- Bumping ONNX Runtime means changing `ORT_VERSION` and both digests in
  `scripts/fetch-onnxruntime.sh` together. `MOLE_TEST_MODELS` then re-checks the
  real models against ADR-0108's numbers.
- `MOLE_LOG=model` records why the module did or did not load. `mole --plugins`
  has a `vision:` line.
