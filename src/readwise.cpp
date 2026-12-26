#include "readwise.h"

#include <QJsonArray>
#include <QRandomGenerator>
#include <QUrlQuery>

#include <algorithm>
#include <limits>

namespace twoup {

namespace {

bool isValidIpv4(const QStringList &labels) {
    if (labels.size() != 4)
        return false;
    for (const QString &label : labels) {
        if (label.isEmpty())
            return false;
        for (QChar c : label) {
            if (c.unicode() > 127 || !c.isDigit())
                return false;
        }
        bool ok = false;
        const int value = label.toInt(&ok);
        if (!ok || value < 0 || value > 255)
            return false;
    }
    return true;
}

bool isValidWebHost(const QString &host) {
    const QString lower = host.toLower();
    if (lower.isEmpty())
        return false;
    if (lower == QLatin1String("localhost"))
        return true;

    if (lower.contains(QLatin1Char(':'))) {
        QString inner = lower;
        if (inner.startsWith(QLatin1Char('[')) && inner.endsWith(QLatin1Char(']')))
            inner = inner.mid(1, inner.size() - 2);
        if (inner.isEmpty() || !inner.contains(QLatin1Char(':')))
            return false;
        for (QChar c : inner) {
            const ushort u = c.unicode();
            const bool ok = (u >= '0' && u <= '9') || (u >= 'a' && u <= 'f') || u == ':' || u == '.';
            if (!ok)
                return false;
        }
        return true;
    }

    if (lower.startsWith(QLatin1Char('.')) || lower.endsWith(QLatin1Char('.')) || lower.contains(QLatin1String("..")))
        return false;

    const QStringList labels = lower.split(QLatin1Char('.'), Qt::KeepEmptyParts);
    if (labels.size() < 2)
        return false;
    for (const QString &label : labels) {
        if (label.isEmpty())
            return false;
    }

    bool allDigits = true;
    for (const QString &label : labels) {
        for (QChar c : label) {
            if (!c.isDigit()) {
                allDigits = false;
                break;
            }
        }
        if (!allDigits)
            break;
    }
    if (allDigits)
        return isValidIpv4(labels);

    for (const QString &label : labels) {
        if (label.startsWith(QLatin1Char('-')) || label.endsWith(QLatin1Char('-')))
            return false;
        for (QChar c : label) {
            if (c.unicode() < 128 && !c.isLetterOrNumber() && c != QLatin1Char('-'))
                return false;
        }
    }

    const QString &tld = labels.last();
    if (tld.startsWith(QLatin1String("xn--")))
        return tld.size() >= 5;
    if (tld.size() < 2)
        return false;
    for (QChar c : tld) {
        if (!c.isLetter())
            return false;
    }
    return true;
}

std::optional<double> parseIsoTimestamp(const QString &stamp) {
    if (stamp.isEmpty())
        return std::nullopt;
    QDateTime dt = QDateTime::fromString(stamp, Qt::ISODateWithMs);
    if (!dt.isValid())
        dt = QDateTime::fromString(stamp, Qt::ISODate);
    if (!dt.isValid())
        return std::nullopt;
    return static_cast<double>(dt.toMSecsSinceEpoch()) / 1000.0;
}

} // namespace

std::optional<QUrl> normalizeUrl(const QString &raw) {
    QString text = raw.trimmed();
    if (text.isEmpty())
        return std::nullopt;
    for (QChar c : text) {
        if (c.isSpace())
            return std::nullopt;
    }

    if (!text.contains(QLatin1String("://"))) {
        qsizetype authorityEnd = text.size();
        for (qsizetype i = 0; i < text.size(); ++i) {
            if (text[i] == QLatin1Char('/') || text[i] == QLatin1Char('?') || text[i] == QLatin1Char('#')) {
                authorityEnd = i;
                break;
            }
        }
        const QString authority = text.left(authorityEnd);
        if (!authority.startsWith(QLatin1Char('['))) {
            const qsizetype colon = authority.indexOf(QLatin1Char(':'));
            if (colon >= 0) {
                const QString afterColon = authority.mid(colon + 1);
                if (afterColon.isEmpty())
                    return std::nullopt;
                for (QChar c : afterColon) {
                    if (c.unicode() > 127 || !c.isDigit())
                        return std::nullopt;
                }
                bool ok = false;
                const int port = afterColon.toInt(&ok);
                if (!ok || port < 1 || port > 65535)
                    return std::nullopt;
            }
        }
        text.prepend(QLatin1String("https://"));
    }

    const QUrl url(text, QUrl::StrictMode);
    if (!url.isValid())
        return std::nullopt;
    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https"))
        return std::nullopt;
    if (url.port() == 0)
        return std::nullopt;
    if (!isValidWebHost(url.host()))
        return std::nullopt;
    return url;
}

bool isAllowedExternalUrl(const QUrl &url) {
    if (!url.isValid())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https"))
        return !url.host().isEmpty();
    if (scheme == QLatin1String("mailto"))
        return !url.path().trimmed().isEmpty();
    return false;
}

std::optional<QUrl> readwiseEndpointUrl(const QString &path,
                                        const QList<QPair<QString, QString>> &queryItems) {
    if (path.isEmpty() || path.contains(QLatin1String("..")) || path.contains(QLatin1Char('?'))
        || path.contains(QLatin1Char('#'))) {
        return std::nullopt;
    }
    QUrl url;
    url.setScheme(QStringLiteral("https"));
    url.setHost(QStringLiteral("readwise.io"));
    url.setPath(path.startsWith(QLatin1Char('/')) ? path : QLatin1Char('/') + path);
    if (!queryItems.isEmpty()) {
        QUrlQuery query;
        for (const auto &item : queryItems)
            query.addQueryItem(item.first, item.second);
        url.setQuery(query);
    }
    if (!url.isValid() || url.host().toLower() != QLatin1String("readwise.io"))
        return std::nullopt;
    return url;
}

std::optional<QUrl> readwiseUpdateUrl(const QString &docId) {
    if (docId.isEmpty() || docId == QLatin1String(".") || docId.contains(QLatin1String(".."))
        || docId.contains(QLatin1Char('/')) || docId.contains(QLatin1Char('\\'))) {
        return std::nullopt;
    }
    const QByteArray encoded = QUrl::toPercentEncoding(docId, "-._~");
    if (encoded.isEmpty())
        return std::nullopt;
    QUrl url;
    url.setScheme(QStringLiteral("https"));
    url.setHost(QStringLiteral("readwise.io"));
    url.setPath(QStringLiteral("/api/v3/update/") + QString::fromLatin1(encoded) + QLatin1Char('/'),
                QUrl::StrictMode);
    if (!url.isValid() || url.host().toLower() != QLatin1String("readwise.io"))
        return std::nullopt;
    return url;
}

QUrl readwiseReaderBaseUrl() {
    return QUrl(QStringLiteral("https://read.readwise.io"));
}

QString readwiseFeedUpdatedAfter(const QDateTime &now, int days) {
    return now.toUTC().addSecs(-static_cast<qint64>(days) * 86400).toString(Qt::ISODate);
}

QList<QPair<QString, QString>> readwiseQueueQueryItems(const QString &location,
                                                       const QString &cursor,
                                                       const QString &updatedAfter) {
    QList<QPair<QString, QString>> items;
    if (!location.isEmpty())
        items.append({QStringLiteral("location"), location});
    if (!updatedAfter.isEmpty())
        items.append({QStringLiteral("updatedAfter"), updatedAfter});
    if (!cursor.isEmpty())
        items.append({QStringLiteral("pageCursor"), cursor});
    return items;
}

QJsonObject readwiseUpdateBody(DocAction action, const QString &docLocation, bool markRead) {
    QJsonObject update;
    if (action == DocAction::SaveToLater) {
        update.insert(QStringLiteral("location"), QStringLiteral("later"));
        return update;
    }
    if (docLocation == QLatin1String("feed")) {
        update.insert(QStringLiteral("seen"), true);
        if (markRead)
            update.insert(QStringLiteral("reading_progress"), 1);
        return update;
    }
    update.insert(QStringLiteral("location"), QStringLiteral("archive"));
    if (markRead) {
        update.insert(QStringLiteral("reading_progress"), 1);
        update.insert(QStringLiteral("seen"), true);
    }
    return update;
}

std::optional<QVariantMap> slimDoc(const QJsonObject &raw, bool unseenOnly) {
    const QString id = raw.value(QStringLiteral("id")).toString();
    if (id.isEmpty())
        return std::nullopt;
    const QJsonValue parentId = raw.value(QStringLiteral("parent_id"));
    if (!parentId.isUndefined() && !parentId.isNull())
        return std::nullopt;

    const QString category = raw.value(QStringLiteral("category")).toString();
    if (category != QLatin1String("article") && category != QLatin1String("email")
        && category != QLatin1String("rss")) {
        return std::nullopt;
    }

    if (unseenOnly) {
        const QString opened = raw.value(QStringLiteral("first_opened_at")).toString();
        if (!opened.isEmpty())
            return std::nullopt;
    }

    QVariantMap out;
    out.insert(QStringLiteral("id"), id);
    out.insert(QStringLiteral("category"), category);
    for (const QString &key : {QStringLiteral("title"), QStringLiteral("author"),
                               QStringLiteral("site_name"), QStringLiteral("source_url")}) {
        const QJsonValue v = raw.value(key);
        if (v.isString() && !v.toString().isEmpty())
            out.insert(key, v.toString());
    }
    if (const QJsonValue wc = raw.value(QStringLiteral("word_count")); wc.isDouble())
        out.insert(QStringLiteral("word_count"), wc.toInt());
    if (const QJsonValue rp = raw.value(QStringLiteral("reading_progress")); rp.isDouble())
        out.insert(QStringLiteral("reading_progress"), rp.toDouble());

    for (const QString &field : {QStringLiteral("saved_at"), QStringLiteral("created_at")}) {
        if (const auto ts = parseIsoTimestamp(raw.value(field).toString())) {
            out.insert(QStringLiteral("savedTime"), *ts);
            break;
        }
    }
    return out;
}

QList<QVariantMap> sortNewestFirst(QList<QVariantMap> items) {
    std::sort(items.begin(), items.end(), [](const QVariantMap &lhs, const QVariantMap &rhs) {
        const double negInf = -std::numeric_limits<double>::infinity();
        const double a = lhs.contains(QStringLiteral("savedTime"))
            ? lhs.value(QStringLiteral("savedTime")).toDouble()
            : negInf;
        const double b = rhs.contains(QStringLiteral("savedTime"))
            ? rhs.value(QStringLiteral("savedTime")).toDouble()
            : negInf;
        if (a != b)
            return a > b;
        return lhs.value(QStringLiteral("id")).toString() > rhs.value(QStringLiteral("id")).toString();
    });
    return items;
}

QString escapeJsonForScript(const QByteArray &json) {
    QString text = QString::fromUtf8(json);
    text.replace(QLatin1String("</"), QLatin1String("<\\/"));
    text.replace(QChar(0x2028), QLatin1String("\\u2028"));
    text.replace(QChar(0x2029), QLatin1String("\\u2029"));
    return text;
}

QueuePages::QueuePages(const QString &location, const QDateTime &now)
    : m_location(location),
      m_unseenOnly(location == QLatin1String("feed")),
      m_updatedAfter(location == QLatin1String("feed") ? readwiseFeedUpdatedAfter(now) : QString()) {}

QueuePages::Error QueuePages::append(const QJsonObject &page) {
    const QJsonValue resultsVal = page.value(QStringLiteral("results"));
    if (!resultsVal.isArray())
        return Error::Malformed;

    const QJsonValue nextVal = page.value(QStringLiteral("nextPageCursor"));
    if (!nextVal.isUndefined() && !nextVal.isNull()) {
        if (!nextVal.isString() || nextVal.toString().isEmpty())
            return Error::Malformed;
        const QString next = nextVal.toString();
        if (m_cursors.contains(next))
            return Error::RepeatedCursor;
        m_cursors.insert(next);
        m_cursor = next;
    } else {
        m_cursor.clear();
    }

    ++m_pagesFetched;
    for (const QJsonValue &entry : resultsVal.toArray()) {
        if (!entry.isObject())
            continue;
        const auto item = slimDoc(entry.toObject(), m_unseenOnly);
        if (!item)
            continue;
        const QString id = item->value(QStringLiteral("id")).toString();
        if (m_ids.contains(id))
            continue;
        m_ids.insert(id);
        m_items.append(*item);
    }
    return Error::None;
}

void QueuePages::excludeArchived(const QString &id) {
    m_ids.insert(id);
    m_items.erase(std::remove_if(m_items.begin(), m_items.end(),
                                 [&](const QVariantMap &item) {
                                     return item.value(QStringLiteral("id")).toString() == id;
                                 }),
                  m_items.end());
}

QList<QVariantMap> QueuePages::newestFirst() const {
    return sortNewestFirst(m_items);
}

DeltaPages::DeltaPages(const QString &updatedAfter) : m_updatedAfter(updatedAfter) {}

DeltaPages::Error DeltaPages::append(const QJsonObject &page) {
    const QJsonValue resultsVal = page.value(QStringLiteral("results"));
    if (!resultsVal.isArray())
        return Error::Malformed;

    const QJsonValue nextVal = page.value(QStringLiteral("nextPageCursor"));
    if (!nextVal.isUndefined() && !nextVal.isNull()) {
        if (!nextVal.isString() || nextVal.toString().isEmpty())
            return Error::Malformed;
        const QString next = nextVal.toString();
        if (m_cursors.contains(next))
            return Error::RepeatedCursor;
        m_cursors.insert(next);
        m_cursor = next;
    } else {
        m_cursor.clear();
    }

    ++m_pagesFetched;
    for (const QJsonValue &entry : resultsVal.toArray()) {
        if (!entry.isObject())
            continue;
        const QJsonObject raw = entry.toObject();
        const QString id = raw.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            continue;
        const QJsonValue parentId = raw.value(QStringLiteral("parent_id"));
        if (!parentId.isUndefined() && !parentId.isNull())
            continue;

        DeltaChange change;
        change.id = id;
        change.location = raw.value(QStringLiteral("location")).toString();
        change.seen = !raw.value(QStringLiteral("first_opened_at")).toString().isEmpty();
        change.slim = slimDoc(raw, false);
        m_changes.append(std::move(change));
    }
    return Error::None;
}

void applyDeltaChanges(QHash<QString, QList<QVariantMap>> &bootstrappedCaches,
                       const QList<DeltaChange> &changes) {
    if (changes.isEmpty())
        return;

    QSet<QString> touchedLocations;
    for (const DeltaChange &change : changes) {
        for (auto it = bootstrappedCaches.begin(); it != bootstrappedCaches.end(); ++it) {
            auto &list = it.value();
            const qsizetype before = list.size();
            list.erase(std::remove_if(list.begin(), list.end(),
                                      [&](const QVariantMap &item) {
                                          return item.value(QStringLiteral("id")).toString() == change.id;
                                      }),
                       list.end());
            if (list.size() != before)
                touchedLocations.insert(it.key());
        }
        if (change.slim && bootstrappedCaches.contains(change.location)) {
            if (change.location != QLatin1String("feed") || !change.seen) {
                bootstrappedCaches[change.location].append(*change.slim);
                touchedLocations.insert(change.location);
            }
        }
    }

    for (const QString &loc : touchedLocations)
        bootstrappedCaches[loc] = sortNewestFirst(bootstrappedCaches.value(loc));
}

QString QueuePicker::pick(QueuePick choice, const QList<QVariantMap> &newestFirst) {
    if (newestFirst.isEmpty())
        return {};
    if (choice == QueuePick::Random) {
        const auto idx = QRandomGenerator::global()->bounded(newestFirst.size());
        return newestFirst.at(idx).value(QStringLiteral("id")).toString();
    }

    const bool oldest = choice == QueuePick::Oldest || (choice == QueuePick::Alternate && m_oldestNext);
    QList<QVariantMap> dated;
    for (const QVariantMap &doc : newestFirst) {
        if (doc.contains(QStringLiteral("savedTime")))
            dated.append(doc);
        else
            break;
    }
    const QList<QVariantMap> &ordered = dated.isEmpty() ? newestFirst : dated;

    auto isAvailable = [&](const QVariantMap &doc) {
        return choice != QueuePick::Alternate || !m_used.contains(doc.value(QStringLiteral("id")).toString());
    };

    QString picked;
    if (oldest) {
        for (qsizetype i = ordered.size() - 1; i >= 0; --i) {
            if (isAvailable(ordered.at(i))) {
                picked = ordered.at(i).value(QStringLiteral("id")).toString();
                break;
            }
        }
    } else {
        for (qsizetype i = 0; i < ordered.size(); ++i) {
            if (isAvailable(ordered.at(i))) {
                picked = ordered.at(i).value(QStringLiteral("id")).toString();
                break;
            }
        }
    }

    if (picked.isEmpty()) {
        m_used.clear();
        picked = (oldest ? ordered.last() : ordered.first()).value(QStringLiteral("id")).toString();
    }
    if (picked.isEmpty())
        return {};

    m_used.insert(picked);
    m_oldestNext = !oldest;
    return picked;
}

void QueuePicker::reset() {
    m_used.clear();
    m_oldestNext = false;
}

} // namespace twoup
