#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QSet>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include <optional>

namespace twoup {

constexpr int kFeedWindowDays = 14;

enum class DocAction {
    Archive,
    SaveToLater,
};

enum class QueuePick {
    Newest,
    Oldest,
    Alternate,
    Random,
};

std::optional<QUrl> normalizeUrl(const QString &raw);
bool isAllowedExternalUrl(const QUrl &url);

std::optional<QUrl> readwiseEndpointUrl(const QString &path,
                                        const QList<QPair<QString, QString>> &queryItems = {});
std::optional<QUrl> readwiseUpdateUrl(const QString &docId);
QUrl readwiseReaderBaseUrl();

QString readwiseFeedUpdatedAfter(const QDateTime &now = QDateTime::currentDateTimeUtc(),
                                 int days = kFeedWindowDays);

QList<QPair<QString, QString>> readwiseQueueQueryItems(const QString &location,
                                                       const QString &cursor = {},
                                                       const QString &updatedAfter = {});

QJsonObject readwiseUpdateBody(DocAction action, const QString &docLocation, bool markRead);

// Keeps only readable top-level documents (article, email, rss). When
// unseenOnly is true (used for Readwise Feed), items with a non-empty
// first_opened_at timestamp are skipped.
std::optional<QVariantMap> slimDoc(const QJsonObject &raw, bool unseenOnly = false);

QList<QVariantMap> sortNewestFirst(QList<QVariantMap> items);

// Escapes JSON for safe embedding inside an inline <script> tag.
QString escapeJsonForScript(const QByteArray &json);

// Collects one full paginated pass over a Readwise Reader location.
class QueuePages {
public:
    enum class Error { None, Malformed, RepeatedCursor };

    explicit QueuePages(const QString &location = QStringLiteral("later"),
                        const QDateTime &now = QDateTime::currentDateTimeUtc());

    QString location() const { return m_location; }
    bool unseenOnly() const { return m_unseenOnly; }
    QString updatedAfter() const { return m_updatedAfter; }
    QString cursor() const { return m_cursor; }
    bool hasMore() const { return !m_cursor.isEmpty(); }
    int pagesFetched() const { return m_pagesFetched; }
    QString waitMessage;

    Error append(const QJsonObject &page);
    void excludeArchived(const QString &id);

    const QList<QVariantMap> &items() const { return m_items; }
    QList<QVariantMap> newestFirst() const;

private:
    QString m_location;
    bool m_unseenOnly = false;
    QString m_updatedAfter;
    QString m_cursor;
    int m_pagesFetched = 0;
    QList<QVariantMap> m_items;
    QSet<QString> m_cursors;
    QSet<QString> m_ids;
};

struct DeltaChange {
    QString id;
    QString location;
    bool seen = false;
    std::optional<QVariantMap> slim;
};

// Collects incremental changes across all locations via `updatedAfter`.
class DeltaPages {
public:
    enum class Error { None, Malformed, RepeatedCursor };

    explicit DeltaPages(const QString &updatedAfter);

    QString updatedAfter() const { return m_updatedAfter; }
    QString cursor() const { return m_cursor; }
    bool hasMore() const { return !m_cursor.isEmpty(); }
    int pagesFetched() const { return m_pagesFetched; }
    QString waitMessage;

    Error append(const QJsonObject &page);
    const QList<DeltaChange> &changes() const { return m_changes; }

private:
    QString m_updatedAfter;
    QString m_cursor;
    int m_pagesFetched = 0;
    QList<DeltaChange> m_changes;
    QSet<QString> m_cursors;
};

void applyDeltaChanges(QHash<QString, QList<QVariantMap>> &bootstrappedCaches,
                       const QList<DeltaChange> &changes);

// Session-scoped quick picker per queue location.
class QueuePicker {
public:
    bool oldestNext() const { return m_oldestNext; }
    QString pick(QueuePick choice, const QList<QVariantMap> &newestFirst);
    void reset();

private:
    QSet<QString> m_used;
    bool m_oldestNext = false;
};

} // namespace twoup
