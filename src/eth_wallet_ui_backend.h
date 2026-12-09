#pragma once

#include <functional>

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

#include "eth_wallet_ui_apply.h"
#include "eth_wallet_ui_asks.h"
#include "eth_wallet_ui_guard.h"
#include "eth_wallet_ui_intent.h"
#include "eth_wallet_ui_scope.h"
#include "rep_eth_wallet_ui_source.h"
#include "logos_module_context.h"

// The Ethereum wallet UI backend.
//
// Every backend call is made here over the generated typed client; the QML half renders and
// makes no module calls of its own. Nothing on this class takes or returns key material: it
// requests signatures and reads which accounts exist, and that is the whole of its reach.
//
// It holds no rule about what may reach the screen. Every scoped value is produced by a pure
// transition in eth_wallet_ui_apply.h and published through publishScope() below, so the guard
// deciding whether a reply is rendered is executed by doctests/test_apply.cpp rather than
// described by a grep over this file.
class EthWalletUiBackend : public EthWalletUiSimpleSource,
                           public LogosModuleContext
{
public:
    EthWalletUiBackend();

    void refresh() override;
    void refreshAccounts() override;
    bool saveContact(QString address, QString name) override;
    void forgetContact(QString address) override;
    void selectAccount(QString address) override;
    void selectChain(int chainId) override;
    void quote(QString requestJson) override;
    void setQuoteAutoRefresh(bool on) override;
    void submitSend(QString requestJson) override;
    void pollSend() override;
    void cancelSend() override;
    void refreshTxStatus(QString hashHex) override;
    void resendBlockedNonce(int chainId) override;
    void dismissResend() override;
    void fetchTxDetails(QString hashHex) override;
    void refreshVerifiedProxy() override;
    void refreshPending() override;
    void chooseTokenSort(QString order) override;
    void acceptIntentSend(QString requestId) override;
    void declineIntentSend(QString requestId) override;
    void askManageAccounts() override;
    void askConfigureRpc() override;
    void askOperateVerifiedRouting() override;
    void askConfigureTokenLists() override;
    void askUnlockWallets(QString paramsJson) override;

    /// The two halves of the selection, overridden onto publishSelection() below. Overriding
    /// rather than shadowing is what makes the withdrawal unavoidable: a handler that
    /// publishes an account or a network gets it whether it asked for it or not.
    void setSelectedAccount(QString address) override;
    void setActiveNetworkJson(QString networkJson) override;

    /// intents_module's delivery, through the generated glue, which takes it from
    /// intents_module only. `evm.transactions.send` is put up for review, and answered once the
    /// human declines it, its send settles or its deadline passes. Taken while the app closes,
    /// it is answered cancelled; once the unload is done, it is refused.
    QString deliver(const QString &dispatch, const QString &intent, const QString &paramsJson,
                    const QString &requester);

protected:
    void onContextReady() override;
    /// The app is closing: what it holds with intents_module ends, and the other side hears so.
    /// Asynchronous until every delivery taken has had its answer's reply.
    LogosShutdown aboutToUnload() override;

private:
    /// The ONE place the selection moves. Withdraws every value the new selection does not
    /// describe, bumps the generation so an in-flight reply for the old one is dropped, and
    /// only then publishes the selection — the other order shows the previous account's
    /// figures under the new name.
    void publishSelection(const QString &account, const QString &networkJson);
    ScopedState scopeSnapshot() const;
    /// The ONLY writer of a scoped property. Everything on screen that means something against
    /// a particular account and network reaches the view through here.
    void publishScope(const ScopedState &s);

    /// The account and network on screen right now: what every reply is checked against.
    Selection shown() const;

    /// Whether the selection has stood still since `gen` was taken. Every synchronous read
    /// spins the event loop, so an answer in hand can already be older than the screen.
    bool selectionHeld(quint64 gen) const { return gen == m_dataGen; }

    /// Move this view's local Send chain cursor to a currently in-scope record.
    bool adoptChain(int chainId);

    /// Enter a guarded async lane: raise its spinner and arm the lapse timer that hands the
    /// guard on when a callback never fires. Both lanes go through here, so neither can be
    /// written with a spinner nobody lowers or a re-run nobody drains.
    bool beginLane(AsyncLane &lane, quint64 *slot);
    /// Hand the guard on: run the re-run queued behind this claim, or take the spinner down.
    void handOnLane(AsyncLane &lane);
    /// Take a bare claim and raise the spinner it drives, arming the lapse that lowers it when
    /// the callback never fires. `InFlight` expires by itself; a published spinner does not, so
    /// one without the other is a spinner nobody takes down. No queue: this covers a claim a
    /// BUTTON takes, and the button is disabled while it is held.
    bool beginClaim(InFlight &claim, quint64 *slot, const SetLoading &setLoading, int legs = 1,
                    int callMs = kCallBudgetMs);

    void loadNetwork();
    void loadAccounts();
    /// Read balances then history, asynchronously. Both legs reach eth_rpc's verified gate,
    /// which spends a probe budget before answering — on the GUI thread that is a freeze.
    void loadBalancesAndHistory();
    void loadFeeTiers();

    /// One quote, priced asynchronously.
    void runQuote(const QString &requestJson, bool interactive);

    /// The resend's second and third legs: price it past the floor, then quote it for review.
    void priceResend(const QJsonObject &blocked, quint64 slot, quint64 gen);
    void quoteResend(const QJsonObject &request, quint64 slot, quint64 gen);
    void endResend(quint64 slot, const QString &error = QString());

    /// Take the order a listing reply rode back on. list_tokens and get_balances both carry
    /// it, so the persisted order reaches the view on whichever lands first. `issuedAt` is
    /// the choice counter the read went out under; see m_sortChoiceGen.
    void adoptTokenSort(const QString &reply, quint64 issuedAt);

    void applyBalancesReply(const QString &reply);
    void applyHistoryReply(const QString &reply);

    /// Start or stop the receipt sweep, and publish which it is. `start()` on a running
    /// timer restarts its interval, so re-arming is deliberately a no-op.
    void setSweep(bool due);

    /// Publish the verified-proxy verdict, and poll it unless verification is confirmed off.
    void applyVerifiedProxy(const QString &verdictJson);

    /// One tick of the verdict poll: probe, or count the tick that could not ask.
    void pollVerifiedProxy();

    /// Surface a backend refusal verbatim on the wallet's own error line.
    bool failed(const QString &reply, const QString &context);
    /// True once the app is closing: nothing new starts, no read, poll, send or ask. A `what`
    /// that would have started is logged.
    bool closing(const char *what = nullptr) const;

    /// Check a delivered request and, when it passes, put it up for review and price it.
    void openIntentReview(const QString &requestJson, const QString &dispatch);
    /// Price the review on screen, unless it is priced or a pricing is under way (that one
    /// prices the current review again as it lands, if the review moved on).
    void priceIntentReview();
    /// The pricing `slot` ended: answered with `reply`, or lapsed with none (empty). Once per
    /// pricing: the reply and the lapse race, and the loser changes nothing.
    void finishIntentPricing(quint64 slot, const QString &reply);
    /// The submission `ticket` got no answer from the sender: whether the send was taken is not
    /// known, so the review ends and its asker hears `timeout`.
    void intentSendUnanswered(quint64 ticket);
    /// A send nobody will follow: one the sender took after its submission had already ended,
    /// or, as the app closes, the wallet's own pending one. It is withdrawn; as the app closes,
    /// only if a read says it still waits on a signer (endSendOnUnload()).
    void withdrawLateSend(const QString &requestId);
    /// As the app closes: read send `requestId` once, which broadcasts it if approved, and withdraw
    /// it only if the read says it still waits on a signer; with no answer it is left as it is.
    /// `ended` gets the last reply (empty for none); the unload waits for both calls.
    void endSendOnUnload(const QString &requestId, std::function<void(const QString &reply)> ended);
    /// Run `withdrawal` on the next turn, out of a reply's stack; held until then (holdCleanup()).
    void withdrawSoon(std::function<void()> withdrawal);
    /// Something out may still leave a send or an ask to withdraw: the unload waits for it.
    void holdCleanup();
    void releaseCleanup();
    /// Withdraw the pending send. Refused once its broadcast is claimed, and then the poll says
    /// how it ends; `reportRefusal` puts that refusal on the wallet's error line.
    void withdrawPendingSend(bool reportRefusal);
    /// The review on screen leaves it: answered `error` with `data`, unless that is empty.
    void endIntentReview(const QString &dispatch, const QString &error, const QJsonObject &data);
    /// Take `dispatch`'s review off the screen, if it is the one shown. Answers nobody.
    void clearIntentReview(const QString &dispatch);
    /// The deadline for `dispatch`: intents_module's backstop less a margin.
    void deliveryDeadlinePassed(const QString &dispatch);

    using Publish = std::function<void(const QJsonObject &state)>;
    /// Ask intents_module for `intent` as `ask`'s newest request, publishing each step; a
    /// request it replaces is withdrawn. The answer comes as `settled` fires (onContextReady).
    void askThrough(IntentAsk &ask, const QString &intent, const QJsonObject &params,
                    const QJsonObject &opened, const Publish &publish);
    /// Read the answer to `ask`'s request `handle`. A call that got no reply is tried again, a
    /// few times, before the ask ends as failed: the request may well have been answered.
    void fetchIntentResult(IntentAsk &ask, const QString &handle, const Publish &publish, int attempt = 1);
    void withdraw(const IntentAsk::Open &open);
    /// Withdraw an ask as the app closes; the unload waits for intents_module's reply.
    void withdrawOnUnload(const IntentAsk::Open &open);
    /// `dispatch` needs nothing more: its answer's call returned, or nobody waits for it.
    void settle(const QString &dispatch);
    void unloadCallDone();
    /// unloadFinished(), once, when the unload began and nothing it waits for is left.
    void finishUnloadIfDone();
    /// The unload's time is up: it finishes with whatever is still out, which is logged.
    void unloadDeadlinePassed();
    /// The Timeout for a call made as the app closes: short, and never past the unload's deadline.
    int unloadCallMs() const;
    void askHandoff(const QString &intent);
    /// The send waiting on a human, and the signer asked to look at it: every change of the
    /// approval handle goes through here.
    void setApprovalHandle(const QString &handle);
    void publishApprovalAsk(const QJsonObject &state);
    /// Answer a delivery of intents_module's, once, in the codes it passes on (intentsModuleError).
    /// Empty `dispatch`: none waiting.
    void respondIntent(const QString &dispatch, bool ok, const QJsonObject &data, const QString &error);
    /// One try at handing intents_module an answer. A reply either way is final; a call that
    /// got no reply is tried again, a few times, but not once the app is closing. `dispatch`
    /// settles when the last try has returned.
    void sendIntentAnswer(const QString &dispatch, bool ok, const QString &dataJson, const QString &error,
                          int attempt);
    /// The pending send settled: the delivery waiting on it hears how.
    void answerSettledDelivery(const QString &requestId);
    /// intents_module started over: its requests and deliveries went with it.
    void intentsRestarted();

    /// Re-enter on a clean event-loop stack. Required from event callbacks: calling out
    /// synchronously from an IPC callback blocks the thread that would deliver the reply.
    void refreshSoon();
    void loadContacts();
    /// Reads the accounts and networks again while either has never been read.
    void retryUnreadStartup();

    bool m_inFlight = false;
    /// One outstanding re-read of a network that could not be read. Withdrawing the chain
    /// leaves the wallet showing dashes, so something has to ask again — but only ever one.
    bool m_networkRetry = false;
    /// A refresh asked for while one was running. Queued rather than dropped: the reads spin
    /// the event loop, so a chain change landing mid-refresh would never be read at all.
    bool m_refreshAgain = false;
    /// Bumped when eth_rpc announces a registry change. list_networks is synchronous and may
    /// dispatch that event inside its own nested loop; an older snapshot must not be published.
    quint64 m_registryGen = 0;
    /// Polls a pending send until it settles. Stopped once nothing is in flight.
    QTimer m_sendPoll;
    /// A `send_status` read is out: one at a time.
    bool m_sendPolling = false;
    /// Counts address-book reads, so only the newest started applies.
    quint64 m_contactsRead = 0;
    QTimer m_accountsPoll;
    QTimer m_startupRetry;
    int m_startupRetries = 0;
    InFlight m_accountsRead;
    /// Sweeps broadcast transactions for receipts. Runs only while a row is pending.
    QTimer m_pendingPoll;
    /// Re-reads the verified-proxy verdict. Stopped only on a confirmed "off" mode.
    QTimer m_vpPoll;
    /// One probe at a time: the async read can outlast the poll interval. No queue and no
    /// spinner, so it is a bare claim rather than a lane.
    InFlight m_vpInFlight;
    /// Verdict polls in a row that learned nothing. Bounded, so a backend that has gone
    /// quiet cannot leave its last "ready" verdict on screen indefinitely.
    int m_vpSilent = 0;

    /// One balances+history read at a time, with exactly one re-read queued behind it.
    AsyncLane m_dataLane;
    /// One sweep at a time — it costs a probe plus a receipt RPC per due row.
    InFlight m_pendingInFlight;
    /// One transaction-details fetch at a time. A bare claim rather than a lane: a second press
    /// of the button should be ignored, not queued behind the first.
    InFlight m_detailsInFlight;
    /// One receipt re-read at a time, on the same terms as the fetch above.
    InFlight m_txStatusInFlight;
    /// One resend at a time, across its receipt check, fee read and quote.
    InFlight m_resendInFlight;
    /// One quote at a time, with exactly one re-price coalesced behind it: a keystroke
    /// arriving mid-call must still be priced, but every keystroke must not be a round-trip.
    AsyncLane m_quoteLane;
    InFlight m_feesInFlight;
    /// One acceptance of another app's request at a time. Which submission a reply belongs to
    /// is m_deliveries' ticket, never the dialog's buttons: the view's copy of `busy` lags.
    InFlight m_intentSendInFlight;
    /// Which intents_module delivery the review on screen and the pending send answer.
    IntentDeliveries m_deliveries;
    /// When each open delivery was taken, for its deadline.
    QHash<QString, QElapsedTimer> m_deliveredAt;
    /// One pricing of a review at a time, as a claim that expires: a reply that never comes
    /// must not leave this review, or the next, unpriced.
    InFlight m_intentPriceInFlight;
    /// The request id the pricing under way is for. Empty once it has ended.
    QString m_intentPricingFor;
    /// Deliveries taken whose answer's call hasn't returned: from deliver() until then, or until
    /// nobody waits for them (intents_module started over). The unload waits for them all.
    QSet<QString> m_unanswered;
    struct PendingAnswer {
        bool ok = false;
        QString dataJson, error;
        int attempt = 1;
    };
    /// Answers whose call got no reply, by dispatch, waiting to be sent again.
    QHash<QString, PendingAnswer> m_answerRetries;
    /// aboutToUnload() ran, and its calls of its own (withdrawals) not answered yet.
    bool m_unloading = false;
    int m_unloadCalls = 0;
    /// Calls whose reply may leave something to withdraw (a send to the sender, a request to
    /// intents_module), and withdrawals queued: from before each starts until it is dealt with.
    int m_cleanupHeld = 0;
    /// Since aboutToUnload(): the unload's calls share what is left of its budget.
    QElapsedTimer m_unloadClock;
    /// The unload is done: unloadFinished() was called, or aboutToUnload() returned Synchronous.
    /// A delivery from then on is refused, as an answer to it might never go out.
    bool m_unloaded = false;
    IntentAsk m_handoffAsk;
    IntentAsk m_unlockAsk;
    IntentAsk m_approvalAsk;
    /// Whether anything queued behind the live quote was a user edit. Carried separately, or a
    /// keystroke arriving behind a timer tick replays as a tick and its refusal is swallowed.
    bool m_quoteAgainInteractive = false;
    /// The newest request seen; what the timer re-sends. Cleared when the dialog closes, so
    /// a tick can never re-price a request the user has walked away from.
    QString m_quoteRequest;
    /// Ask #4's periodic re-price. Runs only while the Send dialog is open.
    QTimer m_quotePoll;
    /// Bumped whenever the account or chain changes, so a reply for the previous one is
    /// dropped. Half the guard only: it knows about moves this view MADE, and is blind to a
    /// move it has not observed — `answersFor` checks the scope the reply itself names.
    quint64 m_dataGen = 0;
    /// The same, one dimension narrower: bumped when the REQUEST changes, so a reply priced
    /// for the previous token, tier or amount cannot land under the new one.
    quint64 m_quoteGen = 0;
    /// Bumped by every token-order CHOICE. Three different reads echo the persisted order, and
    /// one of them may already be in flight when the user picks a different one: its reply
    /// names the order it was replaced by. Compared against the counter each read captured.
    quint64 m_sortChoiceGen = 0;
};
