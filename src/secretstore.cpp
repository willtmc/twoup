#include "secretstore.h"

#include <QByteArray>

#undef signals
#include <libsecret/secret.h>

namespace twoup {

namespace {

const SecretSchema *tokenSchema() {
    static const SecretSchema schema = {
        "com.mclemore.twoup.readwise",
        SECRET_SCHEMA_NONE,
        {
            {"service", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {"account", SECRET_SCHEMA_ATTRIBUTE_STRING},
            {nullptr, static_cast<SecretSchemaAttributeType>(0)},
        },
        0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
    };
    return &schema;
}

class LibSecretStore final : public SecretStore {
public:
    QString loadToken() const override {
        GError *error = nullptr;
        gchar *secret = secret_password_lookup_sync(
            tokenSchema(), nullptr, &error,
            "service", "com.mclemore.twoup",
            "account", "readwise",
            nullptr);
        if (error) {
            g_error_free(error);
            return {};
        }
        if (!secret)
            return {};
        const QString result = QString::fromUtf8(secret);
        secret_password_free(secret);
        return result;
    }

    bool saveToken(const QString &token, QString *errorMessage) override {
        GError *error = nullptr;
        const QByteArray utf8 = token.toUtf8();
        const gboolean ok = secret_password_store_sync(
            tokenSchema(),
            SECRET_COLLECTION_DEFAULT,
            "TwoUp Readwise Reader Token",
            utf8.constData(),
            nullptr,
            &error,
            "service", "com.mclemore.twoup",
            "account", "readwise",
            nullptr);
        if (error) {
            if (errorMessage)
                *errorMessage = QString::fromUtf8(error->message);
            g_error_free(error);
            return false;
        }
        return ok == TRUE;
    }

    void clearToken() override {
        GError *error = nullptr;
        secret_password_clear_sync(
            tokenSchema(), nullptr, &error,
            "service", "com.mclemore.twoup",
            "account", "readwise",
            nullptr);
        if (error)
            g_error_free(error);
    }
};

} // namespace

std::unique_ptr<SecretStore> createLibSecretStore() {
    return std::make_unique<LibSecretStore>();
}

} // namespace twoup
