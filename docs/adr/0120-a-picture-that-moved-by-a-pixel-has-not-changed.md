# ADR-0120: A picture that moved by a pixel has not changed

- **Date:** 2026-12-30
- **Status:** Accepted. Amends [ADR-0063](0063-the-guides-pictures-are-compared-by-eye.md), which stands otherwise.

## Context

ADR-0063 compares the guide's pictures pixel by pixel, each with the one in the same
place, and lets a channel be eight levels out. `12b-search-results` failed that on
nearly every run: the floating label of the query box came out a little wider or
narrower each time. The words were the same. Up to thirteen hundred pixels were
different, by up to seventy levels, because a letter drawn a third of a pixel further
along has other values in every pixel of its edges.

So `make screenshots-check` failed with nothing changed, `make guide-images` rewrote
the picture whenever it ran, and neither told anybody anything. The author's answer was
that slightly different pictures are acceptable and the check has to live with them.

## Decision

A pixel that is different where it stands is looked for within one pixel of there
before it counts: `--reach 1`, in `make guide-images` and in
`scripts/check-screenshots.sh`. It matches when it falls inside the range of the values
found there, widened by that range again to either side, because a thin stroke that
comes to stand between two pixels is half as bright in each. Both pictures are asked, so
a stroke that has gone counts as much as one that has come.

The tolerance of eight levels and the budget of no changed pixels stay as they were.

The label itself is fixed too. The Material style stops shrinking it where it has got to
when the field loses the keyboard, and the walkthrough took the keyboard away within a
few frames of typing. It waits for the box to be still first.

## Reason

- **Only the label.** Enough today: with the wait, sixteen runs of that case gave the
  same picture, where twelve without it gave seven. It leaves the check one unlucky
  label away from failing over nothing again, which is the part the author did not want.
- **Only the comparison.** Not enough: left alone, the label's far end moves by more
  than three pixels, and a reach of that many would hide real changes.
- **A budget of changed pixels.** Rejected in ADR-0063 because it hides a one-word
  change, and that still holds: what the label moved is several times what "16 ms"
  becoming "17 ms" is.
- **A higher tolerance on the level.** Seventy levels is most of the way from the
  guide's grey text to its ground, so it would let whole words come and go.
- **Naming the picture in `EXPECTED`.** Then nothing in that picture is checked, for the
  sake of one label.

## Consequences

- A part of the window that shifts by a single pixel is not reported and its picture is
  not retaken.
- **Two digits of nearly the same shape can pass for one another.** Measured on all the
  pairs at three small sizes and in two fonts: a 6 and an 8 always do, an 8 and a 9
  nearly always, and 3 and 5, or 0 and 6, 8 or 9, about half the time. Every other pair
  is seen at most sizes or all of them. A number that matters is asserted by the test
  that takes the picture, not by the picture.
- `tst_CompareShots` holds both sides of the line: what has to pass, and beside it what
  must not.
