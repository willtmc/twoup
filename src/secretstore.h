#pragma once

#include <QString>

#include <memory>

namespace twoup {

// Stores the Readwise Reader access token. Production uses the desktop Secret
// Service (libsecret); tests inject an in-memory store.
class SecretStore {
public:
    virtual ~SecretStore() = default;
    virtual QString loadToken() const = 0;
    virtual bool saveToken(const QString &token, QString *errorMessage = nullptr) = 0;
    virtual void clearToken() = 0;
};

std::unique_ptr<SecretStore> createLibSecretStore();

class MemorySecretStore : public SecretStore {
public:
    explicit MemorySecretStore(QString initial = {}) : m_token(std::move(initial)) {}
    QString loadToken() const override { return m_token; }
    bool saveToken(const QString &token, QString *errorMessage = nullptr) override {
        if (m_failSave) {
            if (errorMessage)
                *errorMessage = QStringLiteral("Simulated keyring failure");
            return false;
        }
        m_token = token;
        return true;
    }
    void clearToken() override { m_token.clear(); }
    void setFailSave(bool fail) { m_failSave = fail; }

private:
    QString m_token;
    bool m_failSave = false;
};

} // namespace twoup
