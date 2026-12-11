# Finding things

`Ctrl+F` opens a search over the folder you are in, with the keyboard already in the
box — reaching for the mouse to click into a search field is the thing the key exists
to save. `Enter` starts it. While there is nothing to show yet the view says it is
searching, and matches appear as they are found rather than in one lump at the end.

![The search box](images/12-search-box.png)

There is one search, and it is one box: a few words and `Enter` is the whole of the common
case. Everything below is a field on it, none of it is compulsory, and all of it is behind
**More**.

**Plain words look everywhere the index can answer quickly.** In a folder that was indexed,
`kowalski` finds a file called `kowalski-cv.pdf`, a screenshot that says *Kowalski* (when
the scan read text in images), and a document whose author is Kowalski (when it recorded what
files say about themselves). Where images were described, it also adds pictures that look
like the words, after everything else. Each row that was not found by its name says how
it was found — *text in image*, *file details*, *looks like* — and chips above the
results, each with a count, switch any of those groups off. You do not have to remember
which key holds what. In a folder nobody indexed, plain words find names: nothing else can
be answered without opening every file.

**To look inside the files as well**, tick *Also look inside the files* under the words in
*More*, or add `inside:yes` to the line. The same words are then also looked for in what
each file holds, and a row found that way says *inside the file* and shows the line. It is
a switch rather than a second box because it is the same question asked in one more place.
It is off by default because it opens every file the other criteria leave.
`content:` on the line is different: it is a criterion every row must *also* meet, as in
`invoice content:total` — named *invoice* and holding *total*.

A search answers four questions, and the rest of this page is those four in order.
**Where** to look. **What you know about the file.** **What is in it.** And **what about
the things that are not files** — a member of an archive is a file to everybody except a
file manager.

## Where

The tab says where it is aimed under the line, and usually that is already right: a search
opened from a folder searches that folder and everything under it. Changing it is in
**More**, where *Search in* offers three things:

- **This folder** and everything under it, which is where the search opened.
- **A path** you type.
- **Everywhere indexed** — every volume that has ever been scanned, with a picker for one
  of them and how much is in it. `Ctrl+Shift+I` opens the search with this scope already
  set, because *find this across everything I have* is a different question from *search
  here* rather than a different program. `everywhere:yes` on the line does the same thing
  without opening anything.

One sentence under the line says what this scope can be asked:

| It says | It means |
|---|---|
| *not indexed — names, sizes, dates and contents only* | nothing has been scanned here. Everything that does not need an index still works. |
| *indexed 3 days ago, names only* | scanned, but without collecting what the files say about themselves. |
| *indexed 3 days ago, with what the files say about themselves* | scanned in full: cameras, authors and durations can be asked for. |
| *part of this folder is indexed, …; the rest is walked* | the ordinary case — see below. |

### A folder whose subfolder was indexed

This is the normal shape, because people index the big slow tree and not the disk it sits
on. Searching the folder above it uses both: the indexed part answers **instantly**, and
the walk covers the rest and keeps going.

The rows say which. A result that came from a scan carries a quiet ○ and, in its tooltip,
when that scan ran. As the walk reaches each path the row is replaced by what is actually
on disk and the mark goes; once the walk has listed a folder, anything the index claimed
there and the walk did not find is **taken back** — deleted since the scan, or no longer
matching. So the list starts useful and converges on the truth while you read it, and the
status line accounts for both halves until it can say *every row current*.

![A folder answered by both halves](images/12c-search-mixed.png)

Nothing anywhere decides an index is "too old" to use. A folder that changes often is one
you index often, or do not index at all and search directly — which is why the interval below
is the control that matters, and why every index says its own age in the *Indexes* tab.

## What you know about the file

*More* folds out everything that is not needed most of the time.

- **Words**, looked for *anywhere* (the default, described above), *in names* only, or as a
  name that *matches* a shape like `report-*.pdf` or an *expression*. Chosen rather than
  guessed at, because a file really called `a.b` is not a pattern. *Whole words* stops
  `report` matching `reporting`, and makes it a name search. *Also look inside the files*
  adds the files' contents to where plain words are looked for; see below.
- **Time, what it is, and size** are no longer asked here: once there is an answer, the
  chips above it ask them (see [Narrowing what came back](#narrowing-what-came-back)), which
  is quicker and shows what each would leave before you choose it. They are still words on
  the line when you want them before searching — `modified:>7d`, `type:image`,
  `size>10M` — which matters for a walk over a large disk: there they decide what is looked
  at, not only what is shown. On the line, times are typed the way people say them
  (`today`, `this week`, `last 7 days`, `>30d`, `2026-03-01`), sizes the way people write
  them (`10M`, `1.5 GiB`, `500k`), and *type* is a class taken from what is inside the file,
  so a `Dockerfile` is code although it has no suffix.
- **Extension**, which takes a list: `jpg, jpeg, heic`.
- **Path has**, a different question from the name, and the one that does the work when you
  remember the folder and not the file. *not* inverts it, as it does for the name.
- **Skip folders**: `node_modules, .git, build`. It stops the walk descending rather than
  filtering what came back, which is the whole difference on a disk with source code on it.
- **Show**: files, folders, or both; empty files only; hidden files.
- **This folder only**, beside the folder at the top, stops the search going into folders
  inside it.
- **File details**, for what the files state about themselves — a camera, an author, a
  duration. The chip over the results with the same name counts the rows found that way.
  The row appears only where something in the folder was indexed with file details, since
  there is nothing to fill in otherwise. Plain words already look through every detail
  there is. See *Metadata* below.

Everything is *and*. A criterion the index cannot answer is checked afterwards rather than
dropped, and the form says which one made that happen.

### When the scope cannot answer

Asking for a camera over a folder nothing has recorded one for **stops the search**. That
question does not mean *everything*; it means it could not be put, and quietly widening it
is how somebody comes to distrust the whole thing. Two ways out, both one click: *index
this folder*, or *search only the indexed part* — and narrowing says what it has left out.

When the index answers for any of the search, the row under the line says *uses the
index*, with *Indexes…* beside it to open the Indexes tab and refresh them. Which index
and how old it is are said there, per index, rather than in one line about a search that
may span several.

## What is in it

**Inside the files** — the switch under the words, or `content:` on the line — searches
the contents of the files themselves. Text files only, decided by what is in the file
rather than by its suffix, so a program named `.txt` is skipped and a note named `.dat` is
searched. Each hit shows the line it was found on, with its number.

This is the slow one, and it is slow for a reason worth knowing: **the contents are never
indexed**, so it reads the files. That makes narrowing the other criteria first the
difference between seconds and minutes — *PDFs, changed this month, containing "invoice"*
opens only the PDFs changed this month. The line counts what it has opened as well as what
it has found, because this is the search that can take minutes and *read 340 of 1,200* is
the difference between waiting and giving up. Files past a ceiling are left rather than
read, and the line says how many.

![A content search, part way through](images/12d-search-content.png)

## Archives

A scan of a local drive also lists what is inside the zips, tarballs and 7z files it meets,
so `report.pdf` inside `backup.zip` is found by name like anything else. The row says which
archive it came out of, and opening it mounts that archive and lands on the file — which is
what opening a `.zip` from a listing has always done. A content search reaches inside too.

The bounds are deliberate. An archive inside an archive is a row and is not opened, because
following one is a recursion with no floor. A container that gives up more entries than the
ceiling contributes the ceiling and says so on its own row. On a drive that is not local,
listing an archive means fetching it, so large ones are left alone. A corrupt or
password-locked archive costs its own rows and never the scan.

## What an index records, and what it never does

Indexing a folder can also record what each file says about itself: `image.camera`,
`image.iso`, `image.taken`, `doc.author`, `doc.pages`, `media.duration`, `audio.artist`.
That is what makes *the photographs I took with that camera* and *the videos longer than an
hour* answerable at all — not slowly, but at all.

When a scan is asked to, it records two things about images as well: **the text read out of
them**, and **a description of what they show** — not words, but a list of numbers a model
can compare with a description you type. Those are what `text:` and `shows:` search; see
[below](#text-in-images-and-what-a-picture-shows).

**What is never recorded is the contents of the files themselves.** The line sits where it
does because of size. A camera, a lens and a date taken are a few dozen bytes; the text on a
screenshot is a few hundred; a description is about one and a half kilobytes. The photograph
is eight megabytes. Each of the first three is small beside the file it describes, so it is
worth keeping beside your files. An index of what is *in* every file would be the disk
again: a second copy, not a catalogue. So looking inside the files still reads them when
you ask.

The facts come from the same readers that fill a preview's *Details* panel, so the index
and the panel can never tell you different things. The form offers fields for what has
actually been recorded for the folder you are searching. A plugin that records a new fact
gets a field without anybody editing the form, and a fact nothing in scope carries is not
offered.

## Indexing: making one, keeping it fresh, and looking after it

An index is what makes everything above mean anything: it walks a tree once in the
background and records it, and searching that folder afterwards never touches the disk.

**Indexing is a job of its own, not part of a search.** From a listing, Operations ▸ *Index
this folder* (or the command palette) opens the dialog on the folder you are looking at,
already filled in. It does not start a scan behind your back, because what a scan is asked
for is worth a decision rather than a default nobody sees. The *Indexes* tab rescans the
ones you have.

### What a scan is asked for

Four choices, each with its cost stated rather than implied:

| | |
|---|---|
| *Also record what each file says about itself* | one read per file. This is what makes `image.camera` and `media.duration` answerable at all — see above. Off by default: the cost is bounded per file and unbounded in aggregate, and a hundred thousand photographs is a hundred thousand reads. |
| *Also list what is inside archives* | one read for a zip's own listing, a whole pass for a `tar.gz`. On a drive that is not local, listing one means fetching it, so large ones are left alone. |
| *Also read the text in images* | reads the words on every image so that `text:` can find them. The first scan takes roughly a fifth to half a second per image; the dialog multiplies that by the number of images it knows of in the folder, and says how much the index will grow. A later scan reads only images that are new or have changed, so it takes seconds. |
| *Also make images searchable by what they show* | describes every image so that `shows:` can find it. This costs roughly a tenth to a quarter of a second per image the first time, and nothing afterwards for an image that has not changed. The index grows by about one and a half kilobytes per image. |
| *Keep it up to date* | an interval, from every hour through to every month, and *never* to take a folder off the clock again. |
| *Full rescan* | keeps nothing and walks everything, for when you suspect the index. |

Both image options are **off unless you tick them**, and each needs a model downloaded once.
A model is not part of Mole (see [The models](#the-models) below). Until one is installed,
the line under the tick says which model it needs, its size and its licence, and offers a
*Download* button. Ticking the box downloads nothing. You can start the scan before the
download has finished. The scan does everything else, and the finished task and the
*Indexes* tab say plainly what it skipped: *text in images was not read: no model was
installed*. The next rescan asks again by itself, so once the model is in place, nothing
needs to be remembered.

What counts as an image is decided by what is in the file, not by its name, so a screenshot
saved without a suffix is still read. Images too small to hold text or to be worth describing
are skipped: anything under 64 pixels on a side, which covers icons. A very large image is
scaled down before it is read.

A re-scan otherwise **keeps what has not changed**. A folder whose modification time has not
moved has the same contents, so its subtree is carried across rather than walked again —
which on the trees this exists for is the difference between minutes and hours to learn that
nothing much has moved. Nothing is ever carried forward that the scan did not just see in its
parent's listing, which is why a folder that has been deleted disappears rather than
lingering. A drive that does not date its folders gives the scan nothing to work from, so it
walks the lot and says so.

An interval puts the folder on the same clock every other repeating job in Mole uses: it
survives a restart and catches up on a run missed while the machine was off, and a nightly
run costs a walk of what moved rather than of everything. Choosing a different interval for a
folder that is already on one changes it, and a repeat **repeats the scan that created it** —
a tree indexed with metadata is not quietly re-indexed without it a week later.

### The indexes you have

An index is a claim about a tree, and a claim goes out of date. The *Indexes* tab — Workflows ▸
*Indexes* — lists every one you have, stalest first, so how much any search can be trusted is
something you can look at rather than guess.

![The list of indexes](images/26-indexes.png)

Each row says what the index covers, how many entries are in it, **how long ago it was
scanned**, **what kind of scan built it** — *names only* or *with what the files say about
themselves*, the same words the coverage sentence above the search form uses, plus whether
archives were listed — and **whether anything is keeping it fresh**. A tree indexed before
Mole recorded that middle fact says *not known* rather than claiming to have none; one rescan
settles it.

A tree scanned with either image option also says how far that got: *text read from 1,204
images*, *1,198 images described*, or *text in images not read: no model was installed* when
the option was ticked and nothing could do it. Below the list, *Models for reading images*
shows the models that are installed, with their size and a *Remove* button. A model that a
scan is using right now cannot be removed, and the button says so instead.

A row that is on no clock says so in its own colour, because that is the row's real news: it
is as old as its last scan and no newer. *Automation* is the other half of the answer and a
different question — it lists what runs by itself, so an index with no rule does not appear
there at all.

Each row is also where an index is looked after. *Rescan* walks it again, repeating the kind
of scan that built it rather than a poorer one; *Full rescan* keeps nothing. *Repeat* is the
same picker the dialog has, so a tree can be put on a clock or taken off from either place.

**And an index can be thrown away.** *Forget* deletes it, along with any schedule that was
keeping it up to date. No files are touched — an index holds nothing that is not already in
them — so it costs a rescan and no data at all. It asks first because the rescan of a large
tree is not quick, not because anything is at risk.

A scan that is running takes its row over and offers to stop it, with what it has covered so
far. That matters most for a scheduled one: a scan starting by itself while you are working is
otherwise a slowdown with no explanation anywhere. Stopping leaves the index exactly as it was
— the previous contents stay searchable in full and the row's date does not move.

## Text in images, and what a picture shows

Plain words already look at both (see the top of this page). Two keys ask for one of them
alone (see [What a scan is asked for](#what-a-scan-is-asked-for)). **Both are answered
only by the index**, so they search only folders that were indexed with the matching
option ticked.

**`text:` finds an image by the words on it**: a screenshot of a slide, a photograph of a
receipt, a scanned page.

```
text:"prezentacja wyniki"
text:faktura ext:jpg,png modified:<90d
text:'"wyniki kwartalne" zarząd'
```

Each word matches as the start of a word, and a word of six letters or more matches by all
but its last two. That rule is chosen for Polish and works for most inflected languages:
*prezentacja wyniki* finds a slide that says *Prezentacja wyników kwartalnych*. An image that
says only *Prezentacja* is not found, because every word has to be somewhere on the image.
Accents do not matter in either direction, so *wynikow* finds *wyników*. Words in double
quotes inside the value — the third line above — must appear together, in that order, and
none of them is shortened. The price of the rule is precision on short words: `dom` also
finds *domena*. Anything you type is matched as written, so `AND`, `*` and brackets are
just characters.

The best match comes first. Under each result is the part of the text that matched, with
the matched words in `[brackets]`.

**`shows:` finds an image by what it shows**, described in any language:

```
shows:"pies na plaży"
shows:"a dog on a beach" ext:jpg modified:<1y
shows:"Hund am Strand"
```

All three lines above find the same photograph. The description does not have to match any
word in the file: a photograph called `IMG_4412.jpg` is found by what is in it. The most
alike image comes first, and the order is the whole answer: a result carries no score,
because the model's raw similarity is a small number even for a perfect match and would read
as a failure. **Below the model's own threshold nothing is shown at all**, and an empty
answer says *Nothing looked enough like that* rather than listing the least bad images as if
they were answers.

Either key combines with the rest of the line like any other criterion: `ext:`, `modified:`,
a name, a folder. The other criteria narrow the candidates first, so `shows:dog ext:jpg`
compares only the jpgs. Both keys can be used together, and then the results are ordered by
how alike the images are.

That order is the search's answer, and the columns above the results are other views of it:
**Relevance** sits beside *Name*, *Modified* and *Size* whenever the search ranked what it
found, and clicking it puts the ranked order back after you sorted by a column.

**When the folder cannot answer, the line says so instead of showing an empty list**, which
would read as "no image says that":

- *Text in images is searched only in indexed folders* (or *Images are searched by what they
  show only in indexed folders*) — nothing here is indexed.
- *… only in folders indexed with it — photos was indexed without reading text in images* —
  the index exists but was built without the option. A rescan with the box ticked fixes it.
- *… and 2 of the 5 indexed folders here did not read text in images* — after a search over a
  folder whose parts were indexed differently; the results are what the rest could answer.
- *Searching by what an image shows needs the image-search model, which is not installed* —
  the scan dialog offers it.
- *… 40 images described by another model were skipped; a rescan describes them again* —
  descriptions made by two different models cannot be compared, so the ones made by a model
  that is no longer the installed one are left out until a rescan redoes them.

**What these keys will not do**, stated before you find out:

- Text set at a steep angle is read poorly. Text tilted a little is read well; text running
  up the side of a photograph is often missed.
- Very small text in a large photograph may be missed, because a large image is scaled down
  before it is read.
- `shows:` finds what an image *looks like*, not who is in it. *My sister at the lake* finds
  a person at a lake; it does not know your sister.
- `text:` searches the words a model read, not the words on the image. A word it misread is
  missed. A screenshot of clear text is read almost perfectly; a photograph of a crumpled
  receipt is read less well.

### The models

Reading text and describing images are done by two models. Mole does not ship them: together
they are close to 800 megabytes, and most people never need them.

- **Where they come from.** A list of models lives in Mole's own repository on GitHub, so a
  model that moves needs a change to that list, not a new release of Mole. The list is
  fetched only when you open the scan dialog, and the dialog says how old the copy it is
  showing is. Each model's files are downloaded from the addresses on that list, and only
  when you press *Download*, after the dialog has shown the size and the licence.
- **Checked before use.** Each file is compared with the checksum the list gives for it. A
  file that does not match is thrown away and never used. An interrupted download resumes.
- **Where they are kept.** In a `models` folder beside the index, in Mole's data directory
  (`~/.local/share/Mole/Mole/models` on Linux). The *Indexes* tab lists them with their size
  and removes them.
- **Offline once installed.** Once a model is installed, nothing about scanning or searching
  uses the network.

## Typing the whole thing

**A search tab is one box, and the keyboard is already in it.** Ctrl+F opens it and you
type — the line takes the whole vocabulary, so the common case never needs anything else.
Under it, on one row: where the search is aimed — *in* a folder, or *everywhere indexed* —
which is a button that switches between the two, then *Search*, *More* and what the
search said.

Everything else is behind **More**, and the line and the form are one query seen twice:
typing here moves the fields, and changing a field rewrites this. The line teaches the
form's vocabulary to somebody who started with the mouse, and the form explains the line
to somebody who started by typing.

```
report ext:pdf size>10M modified:<30d
holiday type:image image.camera:"X100V" image.iso>800
ext:cpp,h content:"TODO(perf)"
name:/^IMG_\d{4}/ -path:node_modules
text:"prezentacja wyniki" shows:"a dog on a beach"
```

Bare words look anywhere the index can answer quickly, as described at the top of this
page; `name:` makes them a name and nothing else. `key:value`, with `>`,
`<`, `>=` and `<=` for anything numeric or dated. A `-` in front negates. Quotes hold a
space, commas hold a list, and `/…/` holds a regular expression — the one place a pattern
is guessed at, and why the name field has a mode of its own. The metadata keys are keys
like any other, so the vocabulary is one thing rather than two. `text:` and `shows:` are
keys like any other too; they are explained [above](#text-in-images-and-what-a-picture-shows).

Everything is *and*: no *or*, no brackets and no precedence to learn, which is a decision
rather than an omission. A line nobody can read says what is wrong and does not run —
`size>10Q` is a complaint with the offending word marked, and `extn:pdf` asks whether you
meant `ext`, because a typo that quietly searched names is how somebody spends ten minutes
doubting their disk.

`everywhere:yes` is where the search is aimed, said the same way as everything else —
so *every indexed volume* is a word rather than a control, and **More** still has the
picker, the folder itself and which volume, for choosing rather than typing.

The line can be left empty and the fields in **More** used on their own, which is the
same query arriving from the other side.

## Narrowing what came back

A search over a large tree returns more than anyone wants to read, so the answer is
narrowed where it is — straight onto the matches already found, with no walk and no second
query. Above the results sits a strip:

- **Filter names…**, which hides rows whose name does not contain what you type.
- **How it matched** — *Name*, *Text in images*, *File details*, *Looks like* — when plain
  words found rows in more than one way. Each is on; click one to hide those rows.
- **What it is** — *Images*, *Documents*, *Code*, *Folders* and so on, judged by the name so
  nothing is opened to decide it. Click one to show only that kind; click more to show
  several.
- **When it changed** — *Today*, *7 days*, *30 days*, *This year* — and **how big** — *Over 1
  MB*, *Over 100 MB*, *Over 1 GB*. One of each at a time.

Every chip says how many rows it covers, counted over the whole answer, and a chip that
would keep everything or nothing is not offered. The count at the end reads "3 of 41" while
anything is narrowing. A new search starts with every chip off. When a search stopped at its
limit, the chips count the rows it found, not the ones it did not reach — the banner above
says so.

## Doing something with the results

![Actions on the results](images/12b-search-results.png)

The results are a listing, not a wall: arrows move, and a double-click or `Enter` opens a
result the way a pane would — a folder is entered, an archive is opened, and a file goes to
the application your desktop uses for it. `Ctrl+Enter` opens the folder holding a match
**with the cursor on it**, and `F3` previews without leaving. `Down` out of the query box
walks straight into the answers.

Examining twenty results leaves **one** browser tab, not twenty: the first reveal opens one
and every reveal after it moves that same tab. The search stays where it was — its results,
its narrowing and its scroll position — and the tab that opened carries a line back to it,
so being three folders deep is not a puzzle.

Click a column title — **Name**, **Modified**, **Size** — to sort by it, and click it again
to turn the order round. A name sorts from A, a size from the biggest and a date from the
newest, and folders stay at the top either way. A search that ranks its answers, `text:` or
`shows:`, also offers **Relevance**, which returns to the order it ranked them in.

Above them:

- **Show in folder** (`Ctrl+Enter`) — when where it is matters more than what is in it.
- **Preview** — look without leaving the results.
- **Build a set** — turn what was found into a named file set, so the work carries on
  over that set instead of ending when the tab closes. It is a snapshot of what is on
  screen, narrowing included, because those rows are what "these results" means.

## Sets, which outlive the search

![A file set](images/18-file-sets.png)

A set is a named list of files that survives the tab it was made in. Building one from
results is the common route, but anything can be added to one from the Operations menu,
and the point is what happens next: a set is a target like a folder is. Analyse it,
compare it, rename across it, delete from it — the files in it may be scattered over
several drives and it makes no difference.

A set holds locations, not copies. A file that has moved or gone since is shown as
missing rather than quietly dropped, because "where did that go" is a question worth
being able to ask.

### Walking a set

The members have a cursor, so a set is somewhere you can look through rather than a
list you can only act on in bulk. The arrows walk it. **Enter** opens the member
itself — a browser at the folder that holds it, with the cursor already on the file,
not the folder for you to find it in again. **F3** previews it without leaving the
set, in the one preview tab everything else uses. A member whose file has gone says
so and opens nothing, which is the honest answer: opening the folder it used to be in
would look like the file was still there and you had missed it.

### Bookmarking a set

**Ctrl+D** in the Sets tab bookmarks the set you are looking at — the same key that
bookmarks a folder in a browser, doing the same thing to whatever kind of place you
are in. With no set selected there is nothing to bookmark and the key does nothing.

![A folder bookmark and a set bookmark](images/18b-bookmarks-of-both-kinds.png)

The sidebar then holds both kinds, and says which is which without being asked: 📁
for a folder, ☷ for a set. Clicking a bookmarked set shows the Sets tab with that set
current — the tab you already have, not another one — and the Bookmarks menu and the
command palette do exactly the same thing by the same route.

A bookmark points at a set by its id rather than by its name, so renaming the set
leaves the bookmark pointing at it. Deleting the set does not remove the bookmark
either: the row is greyed and keeps its name, because deciding a bookmark has stopped
being useful belongs to the person who made it and not to us.
