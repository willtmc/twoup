#pragma once

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QSettings>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QWindow>

#include <functional>
#include <memory>

#include "readwise.h"
#include "secretstore.h"

class Backend : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString mode READ mode NOTIFY modeChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY queueChanged)
    Q_PROPERTY(QString queueLocation READ queueLocation NOTIFY queueChanged)
    Q_PROPERTY(QString queueState READ queueState NOTIFY queueChanged)
    Q_PROPERTY(bool queueComplete READ queueComplete NOTIFY queueChanged)
    Q_PROPERTY(QVariantList queueItems READ queueItems NOTIFY queueChanged)
    Q_PROPERTY(int queueItemCount READ queueItemCount NOTIFY queueChanged)
    Q_PROPERTY(QString queueProgress READ queueProgress NOTIFY queueChanged)
    Q_PROPERTY(QString queueError READ queueError NOTIFY queueChanged)
    Q_PROPERTY(QString queueNotice READ queueNotice NOTIFY queueChanged)
    Q_PROPERTY(QString tokenError READ tokenError NOTIFY queueChanged)
    Q_PROPERTY(bool oldestFirst READ oldestFirst NOTIFY queueChanged)
    Q_PROPERTY(bool oldestNext READ oldestNext NOTIFY queueChanged)

    Q_PROPERTY(QString loadingMessage READ loadingMessage NOTIFY loadingChanged)
    Q_PROPERTY(QString urlError READ urlError NOTIFY urlErrorChanged)
    Q_PROPERTY(QString lastFailedUrl READ lastFailedUrl NOTIFY urlErrorChanged)

    Q_PROPERTY(bool hasPendingExtraction READ hasPendingExtraction NOTIFY extractionChanged)
    Q_PROPERTY(QString pendingExtractUrl READ pendingExtractUrl NOTIFY extractionChanged)
    Q_PROPERTY(int pendingExtractRequestId READ pendingExtractRequestId NOTIFY extractionChanged)

    Q_PROPERTY(QString articleTitle READ articleTitle NOTIFY articleChanged)
    Q_PROPERTY(QString articleByline READ articleByline NOTIFY articleChanged)
    Q_PROPERTY(QString articleSite READ articleSite NOTIFY articleChanged)
    Q_PROPERTY(QString articleUrl READ articleUrl NOTIFY articleChanged)
    Q_PROPERTY(QUrl articleBaseUrl READ articleBaseUrl NOTIFY articleChanged)
    Q_PROPERTY(QString articleDir READ articleDir NOTIFY articleChanged)
    Q_PROPERTY(QString articleLang READ articleLang NOTIFY articleChanged)
    Q_PROPERTY(QString spreadHtmlDocument READ spreadHtmlDocument NOTIFY articleChanged)
    Q_PROPERTY(int articleRequestId READ articleRequestId NOTIFY articleChanged)
    Q_PROPERTY(QString currentDocId READ currentDocId NOTIFY articleChanged)
    Q_PROPERTY(QString currentDocLocation READ currentDocLocation NOTIFY articleChanged)

    Q_PROPERTY(int currentPage READ currentPage NOTIFY pageChanged)
    Q_PROPERTY(int totalPages READ totalPages NOTIFY pageChanged)
    Q_PROPERTY(bool isLastSpread READ isLastSpread NOTIFY pageChanged)

    Q_PROPERTY(bool actionInFlight READ actionInFlight NOTIFY actionChanged)
    Q_PROPERTY(QString actionFeedback READ actionFeedback NOTIFY actionChanged)
    Q_PROPERTY(bool actionFeedbackIsError READ actionFeedbackIsError NOTIFY actionChanged)

    Q_PROPERTY(QString readingTheme READ readingTheme NOTIFY prefsChanged)
    Q_PROPERTY(QString readingFont READ readingFont NOTIFY prefsChanged)
    Q_PROPERTY(int fontSize READ fontSize NOTIFY prefsChanged)
    Q_PROPERTY(bool windowExposed READ windowExposed NOTIFY windowExposedChanged)

    Q_PROPERTY(QString extractorScript READ extractorScript CONSTANT)

public:
    struct HttpResponse {
        int statusCode = 0;
        QJsonObject json;
        QString error;
        int retryAfterSeconds = 0;
    };
    using HttpCallback = std::function<void(const HttpResponse &)>;
    using HttpRequester = std::function<void(const QUrl &url, const QString &method,
                                             const QJsonObject &body, const QString &token,
                                             HttpCallback cb)>;

    explicit Backend(std::unique_ptr<twoup::SecretStore> secretStore = nullptr,
                     const QString &settingsPath = {},
                     HttpRequester requester = nullptr,
                     const QString &cacheDir = {},
                     QObject *parent = nullptr);

    QString mode() const { return m_mode; }
    bool connected() const { return m_connected; }
    QString queueLocation() const { return m_queueLocation; }
    QString queueState() const { return m_queueState; }
    bool queueComplete() const { return m_queueComplete; }
    QVariantList queueItems() const { return m_visibleItems; }
    int queueItemCount() const { return m_visibleItems.size(); }
    QString queueProgress() const { return m_queueProgress; }
    QString queueError() const { return m_queueError; }
    QString queueNotice() const { return m_queueNotice; }
    QString tokenError() const { return m_tokenError; }
    bool oldestFirst() const { return m_oldestFirst; }
    bool oldestNext() const;

    QString loadingMessage() const { return m_loadingMessage; }
    QString urlError() const { return m_urlError; }
    QString lastFailedUrl() const { return m_lastFailedUrl; }

    bool hasPendingExtraction() const { return !m_pendingExtractUrl.isEmpty(); }
    QString pendingExtractUrl() const { return m_pendingExtractUrl; }
    int pendingExtractRequestId() const { return m_pendingExtractRequestId; }

    QString articleTitle() const { return m_articleTitle; }
    QString articleByline() const { return m_articleByline; }
    QString articleSite() const { return m_articleSite; }
    QString articleUrl() const { return m_articleUrl; }
    QUrl articleBaseUrl() const { return m_articleBaseUrl; }
    QString articleDir() const { return m_articleDir; }
    QString articleLang() const { return m_articleLang; }
    QString spreadHtmlDocument() const { return m_spreadHtmlDocument; }
    int articleRequestId() const { return m_articleRequestId; }
    QString currentDocId() const { return m_currentDocId; }
    QString currentDocLocation() const { return m_currentDocLocation; }

    int currentPage() const { return m_currentPage; }
    int totalPages() const { return m_totalPages; }
    bool isLastSpread() const { return m_totalPages > 0 && m_currentPage >= m_totalPages; }

    bool actionInFlight() const { return m_actionInFlight; }
    QString actionFeedback() const { return m_actionFeedback; }
    bool actionFeedbackIsError() const { return m_actionFeedbackIsError; }

    QString readingTheme() const { return m_readingTheme; }
    QString readingFont() const { return m_readingFont; }
    int fontSize() const { return m_fontSize; }
    bool windowExposed() const { return m_windowExposed; }

    QString extractorScript() const;

    Q_INVOKABLE void init();
    Q_INVOKABLE void connectReadwise(const QString &rawToken);
    Q_INVOKABLE void disconnectReadwise();
    Q_INVOKABLE void selectLocation(const QString &location);
    Q_INVOKABLE void refreshQueue();
    Q_INVOKABLE void toggleSortOrder();
    Q_INVOKABLE void pickDoc(const QString &choice);
    Q_INVOKABLE void openDoc(const QString &id);
    Q_INVOKABLE void openUrl(const QString &rawUrl);
    Q_INVOKABLE bool pasteUrl(const QString &text);
    Q_INVOKABLE void backToQueue();
    Q_INVOKABLE void openOriginalInBrowser();
    Q_INVOKABLE void archiveCurrent(bool markRead);
    Q_INVOKABLE void saveCurrentToLater();

    Q_INVOKABLE void cycleReadingTheme();
    Q_INVOKABLE void toggleReadingFont();
    Q_INVOKABLE void adjustFontSize(int delta);

    Q_INVOKABLE void updatePageState(int page, int total);
    Q_INVOKABLE void reportArticleFailed(int requestId);
    Q_INVOKABLE void requestSpreadGo(int delta);
    Q_INVOKABLE void requestSpreadGoto(int target);
    Q_INVOKABLE void emitSpreadCommand(const QString &cmd);
    Q_INVOKABLE void finishWebExtraction(int requestId, const QString &url, const QString &title,
                                         const QString &byline, const QString &site,
                                         const QString &dir, const QString &lang,
                                         const QString &content);
    Q_INVOKABLE void failWebExtraction(int requestId, const QString &message);
    Q_INVOKABLE bool isAllowedExternal(const QUrl &url) const;
    Q_INVOKABLE QString styledSpreadHtml(const QVariantMap &style) const;
    Q_INVOKABLE void attachWindow(QWindow *window);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void modeChanged();
    void queueChanged();
    void loadingChanged();
    void urlErrorChanged();
    void extractionChanged();
    void articleChanged();
    void pageChanged();
    void actionChanged();
    void prefsChanged();
    void windowExposedChanged();
    void spreadRefreshRequested(bool needsVisibilityCycle);
    void spreadGoRequested(int delta);
    void spreadGotoRequested(int target);
    void spreadCommandRequested(const QString &cmd);

private:
    struct QueueCache {
        QList<QVariantMap> items;
        QDateTime fetchedAt;
    };

    void serveQueue(bool force);
    void cancelActiveQueueWork();
    void fetchBootstrapPage(const QString &location, const QString &token,
                            const std::shared_ptr<twoup::QueuePages> &load, int generation);
    void fetchDeltaPage(const QString &token, const std::shared_ptr<twoup::DeltaPages> &delta,
                        int generation);
    void syncVisibleQueue(const QString &error = {});
    void loadDiskCache();
    void saveDiskCache() const;
    void clearDiskCache() const;
    QString cacheFilePath() const;

    void showQueueView(const QString &notice = {}, const QString &urlError = {},
                       const QString &failedUrl = {});
    void startWebExtraction(const QUrl &url, const QString &docId, const QString &docLocation);
    void showArticle(const QString &title, const QString &byline, const QString &site,
                     const QUrl &url, const QString &dir, const QString &lang,
                     const QString &content, const QString &docId, const QString &docLocation);
    void updateCurrentDoc(twoup::DocAction action, bool markRead);
    void performRequest(const QUrl &url, const QString &method, const QJsonObject &body,
                        const QString &token, HttpCallback cb, bool isListRequest = false);
    void savePrefs();
    static QString readResource(const QString &path);

    std::unique_ptr<twoup::SecretStore> m_secretStore;
    std::unique_ptr<QSettings> m_settings;
    HttpRequester m_requester;
    QString m_cacheDir;
    QNetworkAccessManager m_network;

    QString m_mode = QStringLiteral("queue");
    bool m_connected = false;
    QString m_queueLocation = QStringLiteral("later");
    QString m_queueState = QStringLiteral("needsToken");
    bool m_queueComplete = false;
    QVariantList m_visibleItems;
    QString m_queueProgress;
    QString m_queueError;
    QString m_queueNotice;
    QString m_tokenError;
    bool m_oldestFirst = false;

    QHash<QString, QueueCache> m_queueCache;
    std::shared_ptr<twoup::QueuePages> m_activeBootstrap;
    std::shared_ptr<twoup::DeltaPages> m_activeDelta;
    int m_queueGeneration = 0;
    QPointer<QNetworkReply> m_activeListReply;
    QTimer m_queueTimer;
    QHash<QString, twoup::QueuePicker> m_queuePickers;

    QString m_loadingMessage;
    QString m_urlError;
    QString m_lastFailedUrl;

    int m_requestToken = 0;
    QString m_pendingExtractUrl;
    int m_pendingExtractRequestId = 0;
    QString m_pendingExtractDocId;
    QString m_pendingExtractDocLocation;

    QString m_articleTitle;
    QString m_articleByline;
    QString m_articleSite;
    QString m_articleUrl;
    QUrl m_articleBaseUrl;
    QString m_articleDir;
    QString m_articleLang;
    QString m_spreadHtmlDocument;
    int m_articleRequestId = 0;
    QString m_currentDocId;
    QString m_currentDocLocation;

    int m_currentPage = 1;
    int m_totalPages = 1;

    QSet<QString> m_updatingDocIds;
    bool m_actionInFlight = false;
    QString m_actionFeedback;
    bool m_actionFeedbackIsError = false;

    QString m_readingTheme = QStringLiteral("omarchy");
    QString m_readingFont = QStringLiteral("serif");
    int m_fontSize = 20;

    QPointer<QWindow> m_window;
    bool m_windowExposed = true;
    bool m_wasEverExposed = false;
    bool m_sceneGraphStopped = false;
};
