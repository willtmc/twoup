#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "readwise.h"
#include "secretstore.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class TwoUpTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void normalizeUrlValidatesAndRejects() {
        QCOMPARE(twoup::normalizeUrl("https://example.com")->toString(), QString("https://example.com"));
        QCOMPARE(twoup::normalizeUrl("  example.com/post?a=1  ")->toString(), QString("https://example.com/post?a=1"));
        QCOMPARE(twoup::normalizeUrl("localhost:8080/page")->toString(), QString("https://localhost:8080/page"));
        QCOMPARE(twoup::normalizeUrl("127.0.0.1")->toString(), QString("https://127.0.0.1"));
        QCOMPARE(twoup::normalizeUrl("[::1]:8080/doc")->toString(), QString("https://[::1]:8080/doc"));

        for (const char *bad : {"", "hello", "not a url", "javascript:alert(1)", "file:///etc/passwd",
                                "mailto:a@b.com", "999.1.1.1", "localhost:0", "localhost:99999", ".example.com"}) {
            QVERIFY2(!twoup::normalizeUrl(QString::fromUtf8(bad)).has_value(), bad);
        }

        QVERIFY(twoup::isAllowedExternalUrl(QUrl("https://complete-review.com")));
        QVERIFY(twoup::isAllowedExternalUrl(QUrl("mailto:reader@example.com")));
        QVERIFY(!twoup::isAllowedExternalUrl(QUrl("javascript:alert(1)")));
        QVERIFY(!twoup::isAllowedExternalUrl(QUrl("file:///etc/passwd")));
    }

    void readwiseUrlsAndFeedSupport() {
        const QDateTime fixedNow = QDateTime::fromSecsSinceEpoch(1766707200, QTimeZone::utc());
        QCOMPARE(twoup::readwiseFeedUpdatedAfter(fixedNow), QString("2025-12-12T00:00:00Z"));

        const auto feedQuery = twoup::readwiseQueueQueryItems("feed", "c1", "2025-12-12T00:00:00Z");
        const auto feedUrl = twoup::readwiseEndpointUrl("/api/v3/list/", feedQuery);
        QVERIFY(feedUrl.has_value());
        QVERIFY(feedUrl->toString().contains("location=feed"));
        QVERIFY(feedUrl->toString().contains("updatedAfter=2025-12-12T00%3A00%3A00Z")
                || feedUrl->toString().contains("updatedAfter=2025-12-12T00:00:00Z"));
        QVERIFY(feedUrl->toString().contains("pageCursor=c1"));

        QVERIFY(!twoup::readwiseEndpointUrl("/api/v3/../v2/auth/").has_value());
        QVERIFY(!twoup::readwiseUpdateUrl("../bad").has_value());
        const auto updateUrl = twoup::readwiseUpdateUrl("doc_1");
        QVERIFY(updateUrl.has_value());
        QCOMPARE(updateUrl->toString(), QString("https://readwise.io/api/v3/update/doc_1/"));

        QJsonObject unseenRss{{"id", "f1"}, {"category", "rss"}, {"first_opened_at", QJsonValue::Null},
                              {"saved_at", "2025-12-25T10:00:00Z"}};
        QJsonObject seenRss{{"id", "f2"}, {"category", "rss"}, {"first_opened_at", "2025-12-25T11:00:00Z"},
                            {"saved_at", "2025-12-25T09:00:00Z"}};
        QJsonObject pdf{{"id", "p1"}, {"category", "pdf"}};

        QVERIFY(twoup::slimDoc(unseenRss, true).has_value());
        QVERIFY(!twoup::slimDoc(seenRss, true).has_value());
        QVERIFY(twoup::slimDoc(seenRss, false).has_value());
        QVERIFY(!twoup::slimDoc(pdf, false).has_value());

        twoup::QueuePages feedPages("feed", fixedNow);
        QVERIFY(feedPages.unseenOnly());
        QCOMPARE(feedPages.updatedAfter(), QString("2025-12-12T00:00:00Z"));
        QCOMPARE(feedPages.append(QJsonObject{{"results", QJsonArray{seenRss}}, {"nextPageCursor", "p2"}}),
                 twoup::QueuePages::Error::None);
        QCOMPARE(feedPages.items().size(), 0);
        QCOMPARE(feedPages.cursor(), QString("p2"));
        QCOMPARE(feedPages.append(QJsonObject{{"results", QJsonArray{unseenRss, seenRss}}}),
                 twoup::QueuePages::Error::None);
        QCOMPARE(feedPages.items().size(), 1);
        QCOMPARE(feedPages.items().first().value("id").toString(), QString("f1"));
        QVERIFY(!feedPages.hasMore());

        const auto feedMarkRead = twoup::readwiseUpdateBody(twoup::DocAction::Archive, "feed", true);
        QCOMPARE(feedMarkRead.value("seen").toBool(), true);
        QCOMPARE(feedMarkRead.value("reading_progress").toInt(), 1);
        QVERIFY(!feedMarkRead.contains("location"));

        const auto feedSaveLater = twoup::readwiseUpdateBody(twoup::DocAction::SaveToLater, "feed", false);
        QCOMPARE(feedSaveLater.value("location").toString(), QString("later"));
        QVERIFY(!feedSaveLater.contains("seen"));

        const auto libMarkRead = twoup::readwiseUpdateBody(twoup::DocAction::Archive, "later", true);
        QCOMPARE(libMarkRead.value("location").toString(), QString("archive"));
        QCOMPARE(libMarkRead.value("reading_progress").toInt(), 1);
        QCOMPARE(libMarkRead.value("seen").toBool(), true);
    }

    void escapeJsonEscapesScriptBreakers() {
        const QString escaped = twoup::escapeJsonForScript(QByteArray("\"</script>\xE2\x80\xA8\xE2\x80\xA9\""));
        QVERIFY(!escaped.contains("</script>"));
        QVERIFY(escaped.contains("<\\/script>"));
        QVERIFY(escaped.contains("\\u2028"));
        QVERIFY(escaped.contains("\\u2029"));
    }

    void backendHandlesFeedQueueAndSaveToLater() {
        QTemporaryDir dir;
        struct RecordedCall { QUrl url; QString method; QJsonObject body; };
        QList<RecordedCall> calls;

        auto requester = [&](const QUrl &url, const QString &method, const QJsonObject &body,
                             const QString &, Backend::HttpCallback cb) {
            calls.append({url, method, body});
            Backend::HttpResponse res;
            res.statusCode = 200;
            const QString query = url.query();
            if (url.path() == "/api/v3/list/" && query.contains("location=feed")) {
                res.json = QJsonObject{
                    {"results", QJsonArray{
                        QJsonObject{{"id", "feed-1"}, {"category", "rss"}, {"title", "The Vampire"},
                                    {"site_name", "the Complete Review"}, {"saved_at", "2026-12-25T10:00:00Z"}},
                        QJsonObject{{"id", "feed-seen"}, {"category", "rss"}, {"title", "Already Read"},
                                    {"first_opened_at", "2026-12-25T11:00:00Z"}},
                    }}
                };
            } else if (url.path() == "/api/v3/list/" && query.contains("id=feed-1")) {
                res.json = QJsonObject{
                    {"results", QJsonArray{
                        QJsonObject{{"id", "feed-1"}, {"location", "feed"}, {"title", "The Vampire"},
                                    {"author", "M.A. Orthofer"}, {"site_name", "the Complete Review"},
                                    {"source_url", "https://www.complete-review.com/reviews/polska/reymontw2.htm"},
                                    {"html_content", "<p>A review of Reymont's novel.</p>"}}
                    }}
                };
            } else if (url.path().startsWith("/api/v3/update/")) {
                res.json = QJsonObject{{"id", "feed-1"}};
            }
            cb(res);
        };

        auto secrets = std::make_unique<twoup::MemorySecretStore>("test-token");
        Backend backend(std::move(secrets), dir.filePath("prefs.ini"), requester, dir.filePath("cache"));
        backend.selectLocation("feed");

        QVERIFY(backend.connected());
        QCOMPARE(backend.queueLocation(), QString("feed"));
        QCOMPARE(backend.queueState(), QString("ready"));
        QCOMPARE(backend.queueItemCount(), 1);
        QCOMPARE(backend.queueProgress(), QString("Unseen · last 14 days"));
        QVERIFY(calls.first().url.query().contains("updatedAfter="));

        // Open Feed item, mark as read -> PATCH seen=true, reading_progress=1 (no location=archive)
        backend.openDoc("feed-1");
        QCOMPARE(backend.mode(), QString("article"));
        QCOMPARE(backend.currentDocLocation(), QString("feed"));
        backend.archiveCurrent(true);
        QCOMPARE(backend.mode(), QString("queue"));
        QCOMPARE(backend.queueNotice(), QString("Marked as read."));
        QCOMPARE(backend.queueItemCount(), 0);
        QCOMPARE(calls.last().method, QString("PATCH"));
        QCOMPARE(calls.last().body.value("seen").toBool(), true);
        QCOMPARE(calls.last().body.value("reading_progress").toInt(), 1);
        QVERIFY(!calls.last().body.contains("location"));

        // Re-open Feed item and Save to Later -> PATCH location=later
        backend.openDoc("feed-1");
        backend.saveCurrentToLater();
        QCOMPARE(backend.mode(), QString("queue"));
        QCOMPARE(backend.queueNotice(), QString("Saved to Later."));
        QCOMPARE(calls.last().body.value("location").toString(), QString("later"));
    }

    void diskCacheAndIncrementalDeltaSyncAvoidRateLimits() {
        QTemporaryDir dir;
        int requestCount = 0;
        QList<QUrl> seenUrls;
        bool deltaMode = false;

        auto requester = [&](const QUrl &url, const QString &, const QJsonObject &,
                             const QString &, Backend::HttpCallback cb) {
            ++requestCount;
            seenUrls.append(url);
            Backend::HttpResponse res;
            res.statusCode = 200;
            const QString query = url.query();
            if (!deltaMode && query.contains("location=feed")) {
                res.json = QJsonObject{
                    {"results", QJsonArray{
                        QJsonObject{{"id", "f1"}, {"category", "rss"}, {"title", "First Review"},
                                    {"saved_at", "2026-12-25T09:00:00Z"}},
                        QJsonObject{{"id", "f2"}, {"category", "rss"}, {"title", "Second Review"},
                                    {"saved_at", "2026-12-25T10:00:00Z"}},
                    }}
                };
            } else if (deltaMode && !query.contains("location=") && query.contains("updatedAfter=")) {
                res.json = QJsonObject{
                    {"results", QJsonArray{
                        // f1 was marked seen on another device -> removed from feed
                        QJsonObject{{"id", "f1"}, {"category", "rss"}, {"location", "feed"},
                                    {"first_opened_at", "2026-12-25T12:00:00Z"}},
                        // f3 arrived newly in feed -> added to feed
                        QJsonObject{{"id", "f3"}, {"category", "rss"}, {"location", "feed"},
                                    {"title", "Third Review"}, {"saved_at", "2026-12-25T12:30:00Z"}},
                    }}
                };
            }
            cb(res);
        };

        // First run bootstraps feed and writes queues.json to disk.
        {
            Backend b1(std::make_unique<twoup::MemorySecretStore>("tok"),
                       dir.filePath("prefs.ini"), requester, dir.filePath("cache"));
            b1.selectLocation("feed");
            QCOMPARE(b1.queueItemCount(), 2);
            QCOMPARE(requestCount, 1);
        }

        // Second run loads immediately from disk with ZERO network requests.
        {
            Backend b2(std::make_unique<twoup::MemorySecretStore>("tok"),
                       dir.filePath("prefs.ini"), requester, dir.filePath("cache"));
            b2.init();
            QCOMPARE(b2.queueLocation(), QString("feed"));
            QCOMPARE(b2.queueState(), QString("ready"));
            QCOMPARE(b2.queueItemCount(), 2);
            QCOMPARE(requestCount, 1);

            // Pressing R runs a single incremental updatedAfter delta request (no location=).
            deltaMode = true;
            b2.refreshQueue();
            QCOMPARE(requestCount, 2);
            QVERIFY(!seenUrls.last().query().contains("location="));
            QVERIFY(seenUrls.last().query().contains("updatedAfter="));
            QCOMPARE(b2.queueItemCount(), 2);
            const auto ids = QStringList{
                b2.queueItems().at(0).toMap().value("id").toString(),
                b2.queueItems().at(1).toMap().value("id").toString(),
            };
            QCOMPARE(ids, (QStringList{"f3", "f2"}));
        }
    }

    void switchingTabsCancelsPreviousBootstrap() {
        QTemporaryDir dir;
        QList<Backend::HttpCallback> pendingLaterCallbacks;
        int feedRequests = 0;

        auto requester = [&](const QUrl &url, const QString &, const QJsonObject &,
                             const QString &, Backend::HttpCallback cb) {
            if (url.query().contains("location=later")) {
                pendingLaterCallbacks.append(std::move(cb));
            } else if (url.query().contains("location=feed")) {
                ++feedRequests;
                Backend::HttpResponse res;
                res.statusCode = 200;
                res.json = QJsonObject{{"results", QJsonArray{
                    QJsonObject{{"id", "f1"}, {"category", "rss"}, {"title", "Feed Item"}}
                }}};
                cb(res);
            }
        };

        Backend backend(std::make_unique<twoup::MemorySecretStore>("tok"),
                        dir.filePath("prefs.ini"), requester, dir.filePath("cache"));
        backend.init(); // starts Later bootstrap (in flight)
        QCOMPARE(pendingLaterCallbacks.size(), 1);

        // User switches to Feed before Later finishes -> Later pass must be cancelled.
        backend.selectLocation("feed");
        QCOMPARE(feedRequests, 1);
        QCOMPARE(backend.queueItemCount(), 1);

        // Even if the stale Later response arrives later with a nextPageCursor, it must NOT paginate.
        Backend::HttpResponse staleLater;
        staleLater.statusCode = 200;
        staleLater.json = QJsonObject{{"results", QJsonArray{}}, {"nextPageCursor", "page2"}};
        pendingLaterCallbacks.first()(staleLater);
        QCOMPARE(pendingLaterCallbacks.size(), 1);
        QCOMPARE(backend.queueLocation(), QString("feed"));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Read").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void englishCatalogListsEveryString() {
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());

        auto requester = [](const QUrl &, const QString &, const QJsonObject &,
                            const QString &, Backend::HttpCallback cb) {
            Backend::HttpResponse res;
            res.statusCode = 200;
            res.json = QJsonObject{
                {"results", QJsonArray{
                    QJsonObject{{"id", "a1"}, {"category", "rss"}, {"title", "The Vampire by Wladyslaw Reymont"},
                                {"site_name", "the Complete Review"}, {"word_count", 920},
                                {"saved_at", "2026-12-25T10:00:00Z"}}
                }}
            };
            cb(res);
        };
        Backend backend(std::make_unique<twoup::MemorySecretStore>("tok"), dir.filePath("prefs.ini"), requester, dir.filePath("cache"));
        backend.selectLocation("feed");

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *feedTab = item(window->contentItem(), "tab-feed");
        QVERIFY(feedTab);
        QCOMPARE(feedTab->property("text").toString(), QString("Feed 1"));

        auto *progress = item(window->contentItem(), "queueProgress");
        QVERIFY(progress);
        QCOMPARE(progress->property("text").toString(), QString("Unseen · last 14 days"));

        // Cycling theme via T updates the theme button label.
        auto *themeBtn = item(window->contentItem(), "themeButton");
        QVERIFY(themeBtn);
        QCOMPARE(themeBtn->property("text").toString(), QString("Theme: Omarchy"));
        QTest::keyClick(window, Qt::Key_T);
        QCOMPARE(themeBtn->property("text").toString(), QString("Theme: Paper"));

        // Highlighted Read button uses theme.accentForeground.
        auto *readBtn = item(window->contentItem(), "readButton");
        QVERIFY(readBtn);
        QCOMPARE(readBtn->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());

        // Help popup opens on ? and closes on Escape.
        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void styledSpreadHtmlBakesActiveThemeBeforeFirstPaint() {
        QTemporaryDir dir;
        auto requester = [](const QUrl &, const QString &, const QJsonObject &,
                            const QString &, Backend::HttpCallback cb) {
            Backend::HttpResponse res;
            res.statusCode = 200;
            res.json = QJsonObject{
                {"results", QJsonArray{
                    QJsonObject{{"id", "doc-1"}, {"location", "later"}, {"title", "Sample"},
                                {"source_url", "https://example.com/sample"},
                                {"html_content", "<p>Body text</p>"}}
                }}
            };
            cb(res);
        };

        Backend backend(std::make_unique<twoup::MemorySecretStore>("tok"),
                        dir.filePath("prefs.ini"), requester, dir.filePath("cache"));
        backend.openDoc("doc-1");
        QCOMPARE(backend.mode(), QString("article"));

        const QVariantMap style{
            {"bg", "#eff1f5"},
            {"fg", "#4c4f69"},
            {"muted", "rgba(76, 79, 105, 0.65)"},
            {"rule", "#ccd0da"},
            {"link", "#1e66f5"},
            {"isDark", false},
            {"font", "sans"},
            {"fontSize", 22},
        };
        const QString html = backend.styledSpreadHtml(style);
        QVERIFY(html.contains("--bg: #eff1f5;"));
        QVERIFY(html.contains("--muted: rgba(76, 79, 105, 0.65);"));
        QVERIFY(html.contains("--fs: 22px;"));
        QVERIFY(html.contains("window.TWOUP_STYLE = "));
        QVERIFY(!html.contains("/*__TWOUP_STYLE__*/"));
        QVERIFY(!html.contains("/*__TWOUP_INITIAL_STYLE__*/"));

        // Invalid CSS values must be rejected so style injection is impossible.
        const QString injected = backend.styledSpreadHtml(QVariantMap{
            {"bg", "#eff1f5; } body { display: none"},
            {"fg", "#111111"},
        });
        QVERIFY(!injected.contains("display: none"));
        QVERIFY(injected.contains("--fg: #111111;"));
    }

    void windowExposureTracksHideAndRequestsRepaintOnReturn() {
        QTemporaryDir dir;
        Backend backend(std::make_unique<twoup::MemorySecretStore>("tok"),
                        dir.filePath("prefs.ini"), nullptr, dir.filePath("cache"));

        QQuickWindow win;
        win.resize(800, 600);
        backend.attachWindow(&win);
        QVERIFY(backend.windowExposed());

        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        QVERIFY(backend.windowExposed());

        QSignalSpy exposedSpy(&backend, &Backend::windowExposedChanged);
        QSignalSpy refreshSpy(&backend, &Backend::spreadRefreshRequested);

        // Hiding the window (analogous to Wayland suspended/unexposed workspace)
        // clears windowExposed, and showing it again restores windowExposed and
        // requests a WebEngine repaint.
        win.hide();
        QTRY_VERIFY(!backend.windowExposed());
        QVERIFY(exposedSpy.count() >= 1);

        win.show();
        QVERIFY(QTest::qWaitForWindowExposed(&win));
        QTRY_VERIFY(backend.windowExposed());
        QVERIFY(refreshSpy.count() >= 1);
    }
};

QTEST_MAIN(TwoUpTests)
#include "twoup_tests.moc"
