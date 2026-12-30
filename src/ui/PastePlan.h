#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <functional>

class QDateTime;
class QMimeData;

namespace mole {

/// What pasting the clipboard into a folder would do.
///
/// Decided by what the clipboard offers, in this order, and the first that
/// applies wins:
///
/// 1. **Files** -- the list another file manager's *Copy* puts there. A *Cut* is
///    the same list and is still a copy: Mole does not delete another
///    application's file because of how it got onto the clipboard, which is the
///    rule ADR-0040 set for a drop.
/// 2. **Text that names files** -- every line an absolute path, or a `file://`
///    address, of something that exists. One line that is not makes the whole of
///    it text.
/// 3. **An image** -- the encoded bytes exactly as they were offered, and a PNG
///    only when all there is is a decoded picture.
/// 4. **Any other text**, as UTF-8.
///
/// See MOLE-553.
struct PastePlan
{
    enum class Kind { Nothing, Files, Image, Text };

    Kind kind = Kind::Nothing;
    /// Files: the `file://` address of each, as dropHere() takes them.
    QStringList urls;
    /// How many addresses were on the clipboard and are not files on this
    /// computer. Counted whatever the kind, so nothing pasted can say why.
    int leftOut = 0;
    /// Image and Text: the new file's name and what goes in it.
    QString name;
    QByteArray bytes;
};

/// Sorts `clipboard` into a plan. `now` is what a made-up name says, and `taken`
/// whether the folder already has a name -- a name nobody chose never asks about
/// a collision, it takes the next one that is free.
///
/// A plain function of a QMimeData, so it is tested on one built by hand and
/// never needs a clipboard: the seam ADR-0040 put under a drag.
PastePlan pastePlan(
    const QMimeData& clipboard, const QDateTime& now, const std::function<bool(const QString&)>& taken);

/// Whether the clipboard offers anything pastePlan() could use, from the names of
/// its formats and nothing else.
///
/// Reading a clipboard is asking another application for its bytes and waiting,
/// and this is asked every time the clipboard changes -- so a screenshot is not
/// fetched to find out whether *Paste* is grey. The price is that a clipboard
/// holding only a web address leaves the action on, and the paste says why
/// nothing came of it.
bool clipboardOffersAPaste(const QMimeData& clipboard);

} // namespace mole
