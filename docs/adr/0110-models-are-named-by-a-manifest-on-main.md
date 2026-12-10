# ADR-0110: Models are named by a manifest on main, never by a URL in the binary

- **Date:** 2026-12-10
- **Status:** Accepted

## Context

Reading text in images and finding images by description need models that Mole
downloads on request ([ADR-0108](0108-which-models-read-text-in-images-and-find-images-by-description.md)
chose them). Something has to say which models those are and where their bytes
come from.

The obvious place is a URL in the source, and the author ruled it out. A model on
Hugging Face can be deleted, renamed or made private. If the application carries
its address, the only fix is a release, and every installed copy is broken until
somebody installs that release. Mole is in no distribution's archive, so "until
somebody installs it" can be a long time.

There is already a file read the same way: `latest.json` on `main`, which the
update check fetches over raw.githubusercontent.com with a conditional `GET`
([ADR-0084](0084-the-newest-release-is-stated-in-a-file-at-a-fixed-path.md)).

## Decision

**`models.json`, at the repository root on `main`, names every model Mole may
download.** Each entry gives:
- **`role`**: what the application asks for, `image-text` or `image-search`.
- **`family`**: the code that drives the model.
- **`revision`**: changes whenever any file's bytes change.
- a title, a licence and a home page.
- **`parameters`**: the family's own numbers.
- **`files`**: each with its name, size, SHA-256 and an ordered list of HTTPS
  sources.

A Hugging Face source is pinned to a commit (`/resolve/<commit>/`), never to a
branch, so the bytes behind it cannot change under the published hash.

**The binary carries one address about models**, the manifest's:
`https://raw.githubusercontent.com/Ogefest/mole/main/models.json`.
`MOLE_MODEL_MANIFEST` overrides it for testing, as `MOLE_UPDATE_MANIFEST` does
for the update check.

**`ModelCatalog` reads it** (`src/ui/ModelCatalog.cpp`), with the update check's
conditional `GET`, the same two headers, the same refusal of an unknown format
and the same silence on failure, plus three differences:
- **It is not run at startup.** It is asked when somebody opens the place where
  models are offered (MOLE-479). Mole touches the network for this only when a
  person is looking at the question.
- **It keeps the last good copy**, as `models.json` in the models directory under
  `AppDataLocation`, with its ETag and when it was last confirmed in
  `models.state.json` beside it. Offline, or with GitHub unreachable, the
  catalogue is that copy and says how old it is. A 500, a body cut short, or a
  manifest of an unknown format leave the copy as it was. With no copy ever
  fetched, nothing is offered, and nothing else breaks.
- **At most one model per role is offered**, the first the file lists. An entry
  of a family this build cannot drive, or for a role it does not ask about, is
  skipped quietly. That is what every older copy will see the day a new family
  ships.

**An installed model never needs the manifest again.** The entry it was
installed from is written beside its files (MOLE-476), so scanning and searching
run offline. A manifest that later retires a model only stops offering it.

**`scripts/release.sh` is not involved.** The manifest changes when a model
changes, not when Mole is released.

### What needs a release and what does not

| Change | How it reaches every installed copy |
|---|---|
| A model's files move to another host, or a mirror is added | A commit to `models.json`: new `sources`, same hashes |
| A source disappears | Nothing, if another source is listed; otherwise a commit adding one |
| A better model of a family Mole already drives (a new PaddleOCR export, a SigLIP 2 of another size) | A commit: a new `revision`, files, hashes and `parameters`. Results of the old revision are not compared with the new one's, and a rescan replaces them |
| A tuned threshold or other parameter the family reads | A commit, under a new `revision` if the stored results would mean something different |
| A model withdrawn | A commit removing its entry. Copies already installed keep working |
| A new family (a different OCR architecture, another tokenizer, another output shape) | **A release.** A family is code in `src/modules/vision` |
| A new role (OCR of PDFs, *more like this*) | **A release.** A role is something the application asks for |
| A new manifest format | **A release**, and the old format kept on `main` for as long as older copies should still be offered models |
| The manifest's own address | **Never.** Every binary ever shipped asks that one address |

## Reason

**Why a file on `main` and not a URL in the binary.** That was the author's
requirement, and the table is the argument for it. Every row above the last four
is something that will happen. With a manifest each one is a commit; with a URL
in the binary each one is a release, plus a broken feature for everyone who has
not installed it.

**Why raw.githubusercontent.com and not the GitHub API or a release asset.** The
update check's reasons hold unchanged: raw serves an ETag and `max-age=300`, and
the API is capped at sixty unauthenticated requests an hour per address. A
release asset would change only with a release, which is the thing this exists
to avoid.

**Why ordered sources and hashes rather than one URL.** The hash makes any source
serving the same bytes the same model. A model is never installed on the strength
of a size alone (MOLE-476), so a mirror cannot be used to substitute different
bytes. Sources are tried in order, so a model vanishing from Hugging Face is not
an outage while a second source is listed.

**The second source is not in the first manifest.** The plan was a GitHub release
of this repository, tag `models-1`, carrying each file and its licence. Creating
it is an outward act, and the author was asked on MOLE-475. The manifest ships
with Hugging Face alone. Adding the mirror later is a commit to `models.json` and
nothing more, which is this decision working as intended.

**Why the catalogue is not asked at startup.** Most people will never use these
features, and a request on every start would be a request on behalf of a feature
they have not asked for. Asked when the dialog that offers models is open, it
costs one `GET` exactly when someone is looking at the answer.

**Why the copy and its ETag live in the models directory rather than in the
preferences.** The ETag describes those bytes. If the copy is deleted by hand, a
tag left in the preferences would make the server answer "nothing changed" about
a file that is not there.

## Consequences

- A `MOLE_LOG=model` category records what the catalogue asked, what it got, and
  what it skipped. Failure is otherwise silent.
- `tst_ModelManifest` holds the repository's `models.json` to the rules above:
  - every entry usable by this build;
  - one per role;
  - every Hugging Face source pinned to a commit;
  - every hash one ADR-0108 recorded;
  - every file the parameters name present in the entry.

  `tst_ModelCatalog` checks the fetching against a scripted local server.
  Nothing in `make test` reaches the internet.
- Revisions and file names become paths under the models directory, so the
  parser accepts only plain names (letters, digits, `.`, `_`, `-`, no leading dot,
  no `..`). A manifest cannot name a path outside it.
