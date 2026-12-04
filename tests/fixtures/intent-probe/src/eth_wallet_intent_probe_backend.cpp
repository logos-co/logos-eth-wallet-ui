#include "eth_wallet_intent_probe_backend.h"

#include "logos_sdk.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace {

const QString kIntents = QStringLiteral("intents_module");

QJsonObject parse(const QString& v)
{
    return QJsonDocument::fromJson(v.toUtf8()).object();
}

} // namespace

void EthWalletIntentProbeBackend::onContextReady()
{
    modules().bind_intents(kIntents).onSettled([this](const QString& handle) { fetchResult(handle); });
}

void EthWalletIntentProbeBackend::ask(QString intent, QString paramsJson)
{
    m_handle.clear();
    m_receipt.clear();
    setData(QStringLiteral("{}"));
    setOutcome(QStringLiteral("asking"));
    if (!isContextReady()) {
        setOutcome(QStringLiteral("refused: no intents_module"));
        return;
    }
    modules().bind_intents(kIntents).requestAsyncResult(intent, paramsJson,
        [this](logos::AsyncResult<QString> reply) {
            const QJsonObject r = parse(reply.value);
            if (!reply.ok() || !r.value(QStringLiteral("ok")).toBool()) {
                const QString why = r.value(QStringLiteral("error")).toString();
                setOutcome(QStringLiteral("refused: ") + (why.isEmpty() ? QStringLiteral("call failed") : why));
                return;
            }
            m_handle = r.value(QStringLiteral("handle")).toString();
            m_receipt = r.value(QStringLiteral("receipt")).toString();
            setOutcome(QStringLiteral("waiting"));
            fetchResult(m_handle);   // it may have settled before this reply
        },
        Timeout(10000));
}

void EthWalletIntentProbeBackend::fetchResult(const QString& handle)
{
    if (!isContextReady() || handle.isEmpty() || handle != m_handle) return;
    modules().bind_intents(kIntents).resultAsyncResult(handle, m_receipt,
        [this, handle](logos::AsyncResult<QString> reply) {
            const QJsonObject r = parse(reply.value);
            if (handle != m_handle || r.value(QStringLiteral("state")).toString() != QStringLiteral("settled")) return;
            const QJsonObject result = r.value(QStringLiteral("result")).toObject();
            setData(QString::fromUtf8(QJsonDocument(result.value(QStringLiteral("data")).toObject())
                                          .toJson(QJsonDocument::Compact)));
            setOutcome(result.value(QStringLiteral("ok")).toBool()
                           ? QStringLiteral("ok")
                           : QStringLiteral("error: ") + result.value(QStringLiteral("error")).toString());
        },
        Timeout(10000));
}
