#include <QDebug>

#include <memory>
#include <QPromise>

#include "Infrastructure/Security/LocalAuth/KeyChainClass.h"

namespace Infrastructure::Security {

static const QString service = "keychain.invoke.invoice.app";

KeyChainClass::KeyChainClass(QObject* parent) : QObject(parent) {}

QFuture<QString> KeyChainClass::readKey(const QString& key) {
    auto* readCredentialJob = new QKeychain::ReadPasswordJob(service, this);
    readCredentialJob->setInsecureFallback(false);
    auto result = std::make_shared<QPromise<QString>>(); result->start(); auto future = result->future();
    readCredentialJob->setAutoDelete(true);
    readCredentialJob->setKey(key);

    QObject::connect(
        readCredentialJob, &QKeychain::ReadPasswordJob::finished, this, [this, key, result](QKeychain::Job* job) {
            auto j = static_cast<QKeychain::ReadPasswordJob*>(job);
            if (j->error() == QKeychain::NoError) {
                emit keyRestored(key, j->textData());
                result->addResult(j->textData());
            } else {
                result->addResult(QString{});
            }
            result->finish();
        });

    readCredentialJob->start();
    return future;
}

void KeyChainClass::writeKey(const QString& key, const QString& value) {
    auto* writeCredentialJob = new QKeychain::WritePasswordJob(service, this);
    writeCredentialJob->setInsecureFallback(false);
    writeCredentialJob->setAutoDelete(true);
    writeCredentialJob->setKey(key);
    writeCredentialJob->setTextData(value);

    QObject::connect(
        writeCredentialJob, &QKeychain::WritePasswordJob::finished, this, [this, key](QKeychain::Job* job) {
            auto j = static_cast<QKeychain::WritePasswordJob*>(job);
            if (j->error() == QKeychain::NoError) {
                emit keyStored(key);
            } else {
                emit error(tr("Write key failed: %1").arg(qPrintable(j->errorString())));
            }
        });

    writeCredentialJob->start();
}

void KeyChainClass::deleteKey(const QString& key) {
    auto* deleteCredentialJob = new QKeychain::DeletePasswordJob(service, this);
    deleteCredentialJob->setInsecureFallback(false);
    deleteCredentialJob->setAutoDelete(true);
    deleteCredentialJob->setKey(key);

    QObject::connect(
        deleteCredentialJob, &QKeychain::DeletePasswordJob::finished, this, [this, key](QKeychain::Job* job) {
            auto j = static_cast<QKeychain::DeletePasswordJob*>(job);
            if (j->error() == QKeychain::NoError) {
                emit keyDeleted(key);
            } else {
                emit error(tr("Delete key failed: %1").arg(qPrintable(j->errorString())));
            }
        });

    deleteCredentialJob->start();
}

} // namespace Infrastructure::Security
