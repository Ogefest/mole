#pragma once

#include "core/vision/ModelManifest.h"

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>
#include <QUrl>

#include <optional>

class QNetworkAccessManager;
class QNetworkReply;

namespace mole {

/// Which models Mole may download, and from where: `models.json` on `main`, read
/// the way `UpdateCheck` reads `latest.json`. See ADR-0110.
///
/// **Never asked at startup.** It is asked when somebody opens the place where
/// models are offered (MOLE-479), so Mole touches the network for this only when a
/// person is looking at the question. One conditional `GET` of a raw file on
/// GitHub, which serves an ETag and `max-age=300` and is not counted against the
/// API's sixty unauthenticated requests an hour -- the reasons UpdateCheck gives,
/// unchanged.
///
/// **The last good copy is kept**, as `models.json` in the models directory,
/// beside the models it offered. Offline, or with GitHub unreachable, the
/// catalogue is that copy and says how old it is. A copy that was never fetched
/// means no models are offered, said plainly by the place that offers them, and
/// nothing else breaks. A 500, a body cut short, or a manifest in a format from
/// the future leave the copy in force and say nothing: the same quiet as the
/// update check, for the same reason.
///
/// **An installed model never needs this again.** ModelStore writes the entry it
/// was installed from beside its files, so scanning and searching are offline,
/// and a manifest that later retires a model only stops offering it.
class ModelCatalog : public QObject
{
    Q_OBJECT

public:
    /// The one URL about models that is compiled in. `MOLE_MODEL_MANIFEST`
    /// points it elsewhere, the way `MOLE_UPDATE_MANIFEST` does for the update
    /// check.
    static QUrl defaultManifestUrl();

    /// `directory` is where the copy is kept -- the models directory, which
    /// ModelStore owns. The copy there, if any, is read now.
    explicit ModelCatalog(QString directory, QObject* parent = nullptr);
    ~ModelCatalog() override;

    /// Where the manifest is. For tests; the application uses the default.
    void setManifestUrl(QUrl url);
    /// How long the one attempt gets. Nothing retries.
    void setTimeout(int milliseconds);

    /// Asks for the manifest. False when a request is already out, and then no
    /// second `finished()` follows.
    bool refresh();

    /// What the catalogue offers: at most one model per role, each of a family
    /// this build can drive. Empty when no copy was ever fetched.
    QList<ModelEntry> offered() const { return m_offered; }
    /// The model offered for `role`, or nothing.
    std::optional<ModelEntry> offeredFor(const QString& role) const;

    /// Whether there is a copy at all, fetched now or earlier.
    bool hasCopy() const { return m_hasCopy; }
    /// When the server last vouched for the copy in force -- with the manifest or
    /// with a 304 -- or invalid when it never has. What "the list is three weeks
    /// old" is worked out from.
    QDateTime checkedAt() const { return m_checkedAt; }

    /// How many manifests have been parsed since this was made, the cached copy
    /// included. For the tests: a 304 is supposed to cost no parse, and a
    /// count is the only way to see one not happening.
    int parseCount() const { return m_parses; }

signals:
    /// offered() has changed.
    void changed();
    /// The answer has been dealt with, whatever it was. What a test waits for.
    void finished();

private:
    void handle(QNetworkReply* reply);
    /// Takes `body` as the catalogue if it is one this build reads. False, and
    /// nothing changed, if it is not.
    bool adopt(const QByteArray& body);
    void loadCopy();
    void saveState() const;
    QString copyPath() const;
    QString statePath() const;

    QString m_directory;
    QUrl m_manifest;
    int m_timeout = 10000;
    QNetworkAccessManager* m_network = nullptr;
    QNetworkReply* m_inFlight = nullptr;

    QList<ModelEntry> m_offered;
    bool m_hasCopy = false;
    QString m_etag;
    QDateTime m_checkedAt;
    int m_parses = 0;
};

} // namespace mole
