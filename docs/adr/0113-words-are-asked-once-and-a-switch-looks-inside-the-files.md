# ADR-0113: Words are asked once, and a switch looks inside the files

- **Date:** 2026-12-11
- **Status:** Accepted
- **Amends:** [ADR-0112](0112-plain-words-search-everything-the-index-answers-quickly.md)

## Context

[ADR-0112](0112-plain-words-search-everything-the-index-answers-quickly.md) made plain
words look everywhere the index answers quickly: a file's name, the words read from it if
it is an image, and what it says about itself. Reading a file's contents stayed a
criterion of its own, `content:` on the line and a box called **Text inside** in the form,
because the contents are never indexed and searching them means opening every file.

After using it, the author's verdict on the form was that it now held two boxes that take
words, *Words* and *Text inside*, and nothing on screen said why. The difference is where
the words are looked for and what that costs. A person should not have to learn that
before searching, and the honest description of the two boxes ("one asks the index, the
other opens every file") is not a description of what anybody wants to find. Their
direction was one box and a switch.

## Decision

**One box for words, and a switch: *Also look inside the files*.** With it on, the same
words are also looked for inside each file, and a row matches if they are in its name, on
its image, in its details **or** inside it. On the line it is `inside:yes`.

- It is `Field::Anything` with `flag` set, not a second criterion. A walk checks the name
  first and opens the file only when the name did not answer. Nothing the index stores can
  say it, so it costs what `Content` costs, is never pushed down, and is evaluated last,
  after everything cheaper has narrowed the candidates.
- The index still answers what it holds, at once. With the switch on, a folder the index
  covers is answered the way a partly covered one already was
  ([ADR-0038](0038-a-mixed-list-says-which-rows-are-remembered.md)): the index lists
  its rows and a walk reads the files and adds what it finds inside them. Rows the index
  found by an image's words or a file's details stay as they are.
- A row found inside a file says so ("inside the file") and shows the line, and the chips
  over the results get an *Inside files* chip to narrow by.
- The switch is offered only for plain words. A name pattern (`name:`, a glob, an
  expression, whole words, `not`) is about the name. It is also not offered when the scope
  is everywhere indexed, which is answered from the index and never walked.
- **`content:` stays on the line**, meaning what it always has: a criterion every row must
  also meet (*and*, not *or*). It is the exception that is typed, as the author asked when
  ADR-0112 was taken. The *Text inside* box leaves the form, and with it the *expression*
  and *binary too* boxes. Neither has a word on the line, so they are now reachable only
  through a search saved before this change. If either is missed, it is a key on the line
  to add, not a box to bring back.

## Alternatives considered

- **Keep both boxes and explain them better.** A note under each box would describe the
  machinery, not the intent. Two inputs that take the same thing are the problem.
- **Read inside the files always.** One box and no switch, as ADR-0112 does for the index.
  Lost because it would make every search over an unindexed folder open every file. The
  slow half has to be asked for.
- **A picker of places to look (names, images, details, contents) instead of a switch.**
  More general, but four choices to make before a first search, where the chips over the
  results already narrow by where a row matched once there is an answer. The one decision
  worth making before searching is whether to pay for reading the files.
- **Make the switch turn the words into `content:`** (an *and* across name and contents).
  Lost because it changes what the same words mean when the switch is flipped: a file named
  after the words would stop matching unless it also held them.

## Consequences

- With the switch on, a search over an indexed folder walks it. That is the cost of the
  question, and the form says so under the switch.
- `content:` can no longer be reached from the form, only from the line, like `text:` and
  `shows:`.
- A saved search records `searchInside` and an old one reads it as off. `inside:yes`
  joins the line's vocabulary.
