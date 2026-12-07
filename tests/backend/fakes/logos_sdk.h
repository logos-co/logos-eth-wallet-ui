#pragma once

// Stands in for the logos_sdk.h the builder generates: the typed clients the backend calls,
// answered by the test instead of eth_wallet_backend, tx_sender_module and intents_module, so
// tests/backend/backend_test.cpp drives the backend's slots and deliveries with no Basecamp.

#include <cstdint>
#include <functional>
#include <string>

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVariant>

struct Timeout {
    Timeout() = default;
    explicit Timeout(int ms) : ms(ms) {}
    int ms = 20000;
};

namespace logos {
struct CallError {
    std::string code, message, origin;
    bool ok() const { return code.empty(); }
};
template <typename T>
struct AsyncResult {
    T value{};
    CallError error;
    bool ok() const { return error.ok(); }
};
enum class SubStatus { Armed, Lost, Abandoned };
}  // namespace logos

// A module the backend calls. Every call is recorded. `answers` answers a method, else
// {"ok":true}; an answer may spin the event loop itself, as a real synchronous call does, and
// noReply() is a call that got none. An asynchronous call is answered on the next turn of the
// event loop, or waits in `held` while its method is in `hold`. A reply still queued when the
// fake goes (with the test) goes with it, never into the next test's backend.
class FakeModule {
public:
    QObject ctx;
    static QString noReply() { return QStringLiteral("<no reply>"); }
    struct Call {
        QString method;
        QVariantList args;
    };
    QList<Call> calls;
    QHash<QString, std::function<QString(const QVariantList &)>> answers;
    QSet<QString> hold;
    QList<std::function<void()>> held;
    // How many calls of a method are out at once now, and at most.
    QHash<QString, int> out, most;

    int count(const QString &method) const {
        int n = 0;
        for (const Call &c : calls) n += c.method == method;
        return n;
    }
    void answer(const QString &method, const QString &reply) {
        answers[method] = [reply](const QVariantList &) { return reply; };
    }
    void release() {
        const auto h = held;
        held.clear();
        for (const auto &f : h) f();
    }

protected:
    QString call(const QString &method, const QVariantList &args = {}) {
        calls.push_back({method, args});
        most[method] = qMax(most.value(method), ++out[method]);
        const auto it = answers.constFind(method);
        const QString reply = it != answers.constEnd() ? (*it)(args) : QStringLiteral("{\"ok\":true}");
        --out[method];
        return reply == noReply() ? QString() : reply;
    }
    void callAsync(const QString &method, const QVariantList &args,
                   std::function<void(logos::AsyncResult<QString>)> cb) {
        calls.push_back({method, args});
        const auto it = answers.constFind(method);
        const QString reply = it != answers.constEnd() ? (*it)(args) : QStringLiteral("{\"ok\":true}");
        logos::AsyncResult<QString> res;
        if (reply == noReply()) res.error = {"timeout", "no reply", method.toStdString()};
        else res.value = reply;
        auto deliver = [cb, res] { cb(res); };
        if (hold.contains(method)) held.push_back(deliver);
        else QTimer::singleShot(0, &ctx, deliver);
    }
};

using Cb = std::function<void(logos::AsyncResult<QString>)>;

class FakeWalletBackend : public FakeModule {
public:
    QString list_networks() { return call("list_networks"); }
    QString list_tokens(int chainId) { return call("list_tokens", {chainId}); }
    QString list_accounts() { return call("list_accounts"); }
    QString get_account_labels() { return call("get_account_labels"); }
    QString get_account_wallets() { return call("get_account_wallets"); }
    QString account_roster() { return call("account_roster"); }
    QString signer_wallets() { return call("signer_wallets"); }
    template <typename E>
    QString send(const QString &r, E &&, Timeout) { return call("send", {r}); }
    QString send_status(const QString &id) { return call("send_status", {id}); }
    QString cancel_send(const QString &id) { return call("cancel_send", {id}); }
    QString set_token_sort(const QString &o) { return call("set_token_sort", {o}); }
    QString save_contact(const QString &a, const QString &n) { return call("save_contact", {a, n}); }
    QString forget_contact(const QString &a) { return call("forget_contact", {a}); }
    QString list_contacts() { return call("list_contacts"); }

    void list_accountsAsyncResult(Cb cb, Timeout) { callAsync("list_accounts_async", {}, cb); }
    void get_balancesAsyncResult(const QString &a, Cb cb, Timeout) { callAsync("get_balances", {a}, cb); }
    void get_historyAsyncResult(const QString &a, Cb cb, Timeout) { callAsync("get_history", {a}, cb); }
    void suggest_feesAsyncResult(int chainId, Cb cb, Timeout) { callAsync("suggest_fees", {chainId}, cb); }
    void prepare_sendAsyncResult(const QString &r, Cb cb, Timeout) { callAsync("prepare_send", {r}, cb); }
    void refresh_tx_statusAsyncResult(const QString &a, const QString &h, Cb cb, Timeout) {
        callAsync("refresh_tx_status", {a, h}, cb);
    }
    void get_tx_detailsAsyncResult(const QString &a, const QString &h, Cb cb, Timeout) {
        callAsync("get_tx_details", {a, h}, cb);
    }
    void verified_proxy_stateAsyncResult(Cb cb, Timeout) { callAsync("verified_proxy_state", {}, cb); }
    void refresh_pendingAsyncResult(const QString &a, Cb cb, Timeout) { callAsync("refresh_pending", {a}, cb); }
    void cancel_sendAsyncResult(const QString &id, Cb cb, Timeout) { callAsync("cancel_send_async", {id}, cb); }
    void send_statusAsyncResult(const QString &id, Cb cb, Timeout) { callAsync("send_status_async", {id}, cb); }

    void onBalances_updated(std::function<void(QString)> cb) { balancesUpdated = std::move(cb); }
    void onSend_status_changed(std::function<void(QString)> cb) { sendStatusChanged = std::move(cb); }
    void onTx_status_changed(std::function<void(QString)> cb) { txStatusChanged = std::move(cb); }
    void onAccounts_changed(std::function<void(int)> cb) { accountsChanged = std::move(cb); }
    void onTokens_changed(std::function<void(int)> cb) { tokensChanged = std::move(cb); }
    void onToken_sort_changed(std::function<void(QString)> cb) { tokenSortChanged = std::move(cb); }
    void onNetworks_changed(std::function<void(int)> cb) { networksChanged = std::move(cb); }
    std::function<void(QString)> balancesUpdated, sendStatusChanged, txStatusChanged, tokenSortChanged;
    std::function<void(int)> accountsChanged, tokensChanged, networksChanged;
};

class FakeSender : public FakeModule {
public:
    void prepareAsyncResult(const QString &r, Cb cb, Timeout) { callAsync("prepare", {r}, cb); }
    void sendAsyncResult(const QString &r, Cb cb, Timeout) { callAsync("send", {r}, cb); }
};

// intents_module, as bound by bind_intents(). Every respond is recorded; `replies` says, in turn,
// what each gets back: taken, refused (it no longer waits for the delivery), or a call that
// failed (no reply in time). Once they run out, it is taken. While `holdResponds`, the replies
// wait in `heldResponds` for releaseResponds(). A request is answered `requestReply`, held in
// `heldRequests` while `holdRequests`.
class FakeIntents {
public:
    QObject ctx;
    enum Reply { Take, Refuse, Fail };
    struct Respond {
        QString dispatch;
        bool ok = false;
        QString dataJson, error;
        int timeoutMs = 0;
    };
    QList<Respond> responds;
    QList<Reply> replies;
    bool holdResponds = false;
    QList<std::function<void()>> heldResponds;
    QStringList requests, cancels;
    QString requestReply = QStringLiteral("{\"ok\":false,\"error\":\"unavailable\"}");
    bool holdRequests = false;
    QList<std::function<void()>> heldRequests;
    std::function<void(QString)> settled;
    std::function<void(logos::SubStatus, std::uint64_t)> subscription;

    Reply next() { return replies.isEmpty() ? Take : replies.takeFirst(); }
    void releaseFirstRespond() {
        if (!heldResponds.isEmpty()) heldResponds.takeFirst()();
    }
    void releaseRequests() {
        const auto h = heldRequests;
        heldRequests.clear();
        for (const auto &f : h) f();
    }
    void releaseResponds() {
        const auto h = heldResponds;
        heldResponds.clear();
        for (const auto &f : h) f();
    }
};

class IntentsClient {
public:
    explicit IntentsClient(FakeIntents *f) : f(f) {}
    void onSettled(std::function<void(QString)> cb) { f->settled = std::move(cb); }
    void onSubscriptionStatus(std::function<void(logos::SubStatus, std::uint64_t)> cb) { f->subscription = std::move(cb); }
    void requestAsyncResult(const QString &intent, const QString &, Cb cb, Timeout) {
        f->requests << intent;
        auto deliver = [cb, reply = f->requestReply] { cb({reply, {}}); };
        if (f->holdRequests) f->heldRequests.push_back(deliver);
        else later(deliver);
    }
    void resultAsyncResult(const QString &, const QString &, Cb cb, Timeout) {
        later([cb] { cb({QStringLiteral("{\"ok\":false,\"error\":\"unknown_handle\"}"), {}}); });
    }
    void cancelAsyncResult(const QString &handle, const QString &, Cb cb, Timeout) {
        f->cancels << handle;
        later([cb] { cb({QStringLiteral("{\"ok\":true}"), {}}); });
    }
    void respondAsyncResult(const QString &dispatch, bool ok, const QString &data, const QString &error, Cb cb,
                            Timeout t) {
        f->responds.push_back({dispatch, ok, data, error, t.ms});
        const FakeIntents::Reply r = f->next();
        logos::AsyncResult<QString> res;
        if (r == FakeIntents::Fail) res.error = {"timeout", "no reply from intents_module", "intents_module"};
        else res.value = r == FakeIntents::Take ? QStringLiteral("{\"ok\":true}") : QStringLiteral("{\"ok\":false}");
        auto deliver = [cb, res] { cb(res); };
        if (f->holdResponds) f->heldResponds.push_back(deliver);
        else later(deliver);
    }

private:
    FakeIntents *f;
    void later(std::function<void()> fn) { QTimer::singleShot(0, &f->ctx, std::move(fn)); }
};

struct LogosModules {
    FakeWalletBackend eth_wallet_backend;
    FakeSender tx_sender_module;
    FakeIntents intents;
    IntentsClient bind_intents(const QString &) { return IntentsClient(&intents); }
};
