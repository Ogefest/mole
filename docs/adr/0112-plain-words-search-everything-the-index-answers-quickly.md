# ADR-0112: Plain words search everything the index answers quickly

- **Date:** 2026-12-11
- **Status:** Accepted

## Context

Since the first search box, a plain word on the search line meant a substring of the
file's name ([ADR-0067](0067-a-search-is-one-box-and-scope-is-part-of-the-query.md) kept that when the line
became the query). Everything else a search can ask has its own key:
- `content:` reads the bytes of each file;
- `text:` asks the words read from images ([ADR-0109](0109-what-is-derived-from-a-files-contents-is-indexed-when-a-scan-asks.md));
- `shows:` asks what a picture shows;
- a fact key such as `image.camera:` asks what a file says about itself.

On 2026-12-10 the author indexed a folder of screenshots with text reading on. They
typed a name they knew was on dozens of them and got nothing, while `text:` and that
name found 75. Their judgement: nobody will remember which key holds what, and a
search should look in everything that was indexed by default. When there is too
much, the answer should be narrowed by unticking what does not fit.

## Decision

**Plain words mean `Field::Anything`.** On an index, a file matches when any of these
holds:
- its name contains the words;
- its transcript matches them, by the `text:` rule;
- any of its facts contains them.

A walk cannot read transcripts or facts without opening every file, so a walk
answers plain words by the name, as before.

**`content:` stays the key you have to ask for.** It opens every candidate file, and
making it the default would turn every search of a large tree into a read of it.

**The index answers with three queries and joins them**, rather than one query with
an `OR`. FTS5's `MATCH` cannot appear inside an `OR` with other conditions. Three
queries also say, for free, where each row matched (`IndexSearchHit::sources`).
- The order is names, then transcripts best first (bm25), then facts.
- A row found twice stays where it first appeared and gains the second source.
- Each query is capped at the search's limit, and so is the joined list.

**Images that look like the words come last.** This happens only where a volume in
scope has described images and the image-search model is installed. The words are
then also compared with the stored vectors, and at most 100 images above the
model's threshold are added after every other row, marked "looks like".
- The model session is kept between searches in a tab and closed two minutes after
  the last one. Plain words would otherwise pay to load the model on every search.
  Closing it means the indexes tab can still remove the model.
- An empty answer is "no match", not "nothing looked like that": plain words asked
  for more than pictures.

**A name alone is still one key away.** `name:` on the line, or the More form's
"in names", "name matches" and "name expression", keeps the old meaning. So do
whole words and `not`, which only a name can answer.

**Each row says how it matched, and the answer can be narrowed by it.** Chips above
the results ("Name", "Text in images", "File details", "Looks like"), each with
its count, switch those rows off and on without searching again. A row that did not
match by its name carries a word saying how it did.

**Where the index primes and a walk corrects** (a folder that holds indexed
volumes; [ADR-0038](0038-a-mixed-list-says-which-rows-are-remembered.md)), the walk
confirms or withdraws only the rows that matched by name. A row found by its
transcript or facts is not something a name-reading walk can judge. It stays,
marked as remembered, like every index row the walk has not looked at.

## Reason

- **The author asked for it**, and the failure it fixes is the plainest one a search
  can have: the answer exists and the obvious question does not find it.
- **Separate keys were the alternative, and they had already failed.** They make
  the person know how a file was indexed before they can find it.
- **Folding transcripts into `content:`** was refused in MOLE-480 and is still
  refused. One key would then have two engines and two freshnesses: the live
  bytes, and what a scan read.
- **Asking everything, `content:` included**, would make the default search the
  slowest one. Opening every file is the cost the planner's ladder exists to
  avoid.
- **Showing "looks like" inline by score**, mixed with the rest, was rejected.
  Cosine similarity between words and pictures is a weak signal: real matches
  measure 0.09 to 0.19 under SigLIP 2 ([ADR-0108](0108-which-models-read-text-in-images-and-find-images-by-description.md)). Rows that matched the words
  themselves should not be pushed down by it, so the vector matches come after
  them and are labelled.
- **Narrowing after the search, not before it**, is what the author described. It
  is also cheaper: a chip filters rows already in memory and asks nothing again.

## Consequences

- A plain search over an indexed folder now runs three SQL queries instead of one.
  Each is indexed or a single pass over a table: names over `name_folded`,
  transcripts through FTS5, facts as one pass over `file_facts`. Measured in the
  tests, the cost is milliseconds.
- Over a folder with described images, a plain search also embeds the words. The
  first search in a tab loads the model; later ones reuse it for two minutes.
- Saved queries store `anything` for plain words from now on. A query saved before
  this stored `name` and keeps meaning the name.
- A search typed as `report` over an indexed volume can now list a file not called
  report. Each such row says why it is there, and the chips remove those rows.
- The facets of MOLE-494 build on the same strip.
