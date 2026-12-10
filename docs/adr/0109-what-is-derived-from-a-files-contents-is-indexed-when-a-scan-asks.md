# ADR-0109: What is derived from a file's contents is indexed when a scan asks

- **Date:** 2026-12-10
- **Status:** Accepted. Amends
  [ADR-0039](0039-what-a-file-says-about-itself-is-indexed.md), whose argument
  still holds for everything it was about.

## Context

[ADR-0039](0039-what-a-file-says-about-itself-is-indexed.md) let the index keep
what a file says about itself and refused what is in it: "an index of the contents
is the disk again". The epic *Finding an image by what it shows or says* needs two
things that come from contents:

- the text read out of a screenshot by OCR, so `text:` can find it by its words;
- a vector describing what a photograph shows, so `shows:` can find it from a
  description ([ADR-0108](0108-which-models-read-text-in-images-and-find-images-by-description.md)
  chose the models).

Neither is the file. A transcript of a screenshot is a kilobyte or two. A vector
is 768 numbers, 1,536 bytes at half precision. The file each describes is a
quarter of a megabyte or eight megabytes. They are derived from the contents and
bounded, the same order of size as the metadata ADR-0039 accepted, and the same
asymmetry ADR-0039 rested on.

There was a second problem, about lifetimes. A scan writes a new generation of rows
and throws an abandoned one away
([ADR-0035](0035-a-scan-is-swapped-in-not-cleared-and-refilled.md)), and an
incremental scan copies what has not changed into the new generation. That is
right for a row that costs microseconds. A transcript costs a fraction of a second
of CPU. Kept on the row, a three-hour OCR scan cancelled at two hours would lose
two hours of work.

## Decision

**Derived, bounded descriptions of a file's contents are indexed when the scan
asks for them. Raw contents are not**, and that includes the full text of text
files. A scan asks only when the person starting it ticks the option (MOLE-478,
MOLE-479). The line moves to where its own argument puts it, the size of what is
stored:
- **a transcript is cut at 32 KiB of UTF-8**, where a character starts;
- **a vector of more than 2,048 dimensions is refused.**

Both bounds are enforced by `IndexDatabase::writeDerived()`, not trusted to the
caller.

**Schema version 7** adds three tables:
- **`derived`**: one row per file and kind (`text` or `vector`), keyed by the
  file's identity on its volume (volume, path, size, modification time) and the
  model revision that produced it.
- **`derived_vectors`**: the vector of a `vector` row, at unit length, in
  little-endian half precision.
- **`derived_text`**: an FTS5 table whose rowid is the `derived` row's id,
  tokenised `unicode61 remove_diacritics 2`.

It also adds two nullable volume columns recording whether the scan was asked to
read images (`imageText`, `imageSearch`), and an index on `files(volume_id, path)`.

**A result is keyed by the file and not by its row.** It is answered while the
volume's current scan has a file at that path with that size and modification
time, and it needs nothing copied for that to stay true. In practice:
- an incremental scan keeps it for free;
- an abandoned scan keeps it, which is the point;
- `commitScan()` deletes, in its own transaction, the results whose key matches
  no row of the generation it commits. A deleted or changed file takes its
  transcript with it.

An image that had no text gets a row with an empty body, so the next scan knows
it was looked at.

**FTS5 is probed, not assumed.** `open()` asks
`sqlite_compileoption_used('ENABLE_FTS5')`. Without it, `derived_text` is not
created and `fullTextAvailable()` is false. A transcript is then refused with
"This build's SQLite cannot search text", while vectors, scanning and everything
else work. The table is created outside the migrations, so an index migrated
where FTS5 was missing gets it the first time it is opened where it is not.

## Reason

**Why derived contents are on the near side of ADR-0039's line.** ADR-0039 did
not object to contents as such. It objected to an index whose size is a question
about the disk. A transcript cut at 32 KiB and a vector of at most 2,048 halves
are bounded per file, as metadata is. A folder of 100,000 images adds at most
3.2 GB of text in the worst case, about 200 MB in practice, plus 150 MB of
vectors. That is the size of what the scan already keeps, not of the 100,000
images. The full text of ordinary text files has no such bound. It is the disk
again, and it stays out.

**Why the key is the file's identity and not `files.id`.** The alternative was to
carry results forward the way facts are carried (`carryForward()` copies
`file_facts` onto the new rows). That still loses everything an abandoned scan
read, because its generation is thrown away, which is exactly the case that
matters. It also copies a kilobyte per image on every incremental scan.
Path, size and modification time are what the incremental scan already trusts
to say a file has not changed, so a result trusts them too.

**Why not contentless FTS5** (`content=''`), which would be smaller. It cannot
produce a snippet. A hit in a two-kilobyte transcript that does not say where is
one nobody can check, and `text:` shows the matched words on the row (MOLE-480).
The transcript is bounded, so storing it once is affordable.

**Why `remove_diacritics 2`.** OCR drops and invents diacritics: the chosen model
reads `Ź` as `Ż` ten times in the fixtures (ADR-0108). Someone typing a query may
not type them at all. `wynikow` has to find `wyników`. Level 1 leaves a letter
alone when it carries more than one mark, and 2 does not.

**Why half precision.** The similarity scan in MOLE-481 reads every vector of a
volume per query. At 768 dimensions 100,000 images are 150 MB that way, against
300 MB at single precision, and ADR-0108 measured half precision as losing
nothing at the third decimal.

**Why the new index on `files(volume_id, path)`.** Every way a result meets its
file goes by path: a search joining a transcript to the row it describes, the
sweep at the end of a scan, and the vector fetch for a pushed-down query. Without
the index each of those is a scan of the volume's rows per result. It costs
roughly a third more index file on a large volume, and a few seconds once, when
an existing index is upgraded.

**Why the probe is a seam.** Debian's SQLite and Qt's bundled one both have
FTS5, so on the machines the tests run on the other answer can only be produced
by pretending. `setFullTextProbe()` is that pretence, and it is the only way the
"index opens without FTS5" promise is checked.

## Consequences

- `IndexVolume::imageOptionsKnown` tells a volume last scanned before schema 7
  ("not known") from one scanned without images ("no"). A search treats both as
  not covered (MOLE-480, MOLE-481).
- `IndexDatabase` has the calls the rest of the epic builds on:
  - `writeDerived()`, through the serialised writer and in batches
    ([ADR-0065](0065-the-index-serialises-writers-and-lets-readers-through.md));
  - `derivedStamps()`, which tells a scan what it need not read again;
  - `matchText()`, a ranked FTS5 match with snippets, restricted to volumes and
    a folder;
  - `vectors()`, the current vectors of one revision for a list of paths.

  The query language on top of them (`text:`, `shows:`) belongs to MOLE-480 and
  MOLE-481.
- Results outlive the scan that produced them but not the file. A volume
  forgotten takes its results with it: by cascade for the rows and vectors, and
  explicitly for the text, which no foreign key reaches.
