// EthWalletUiBackend's slots and deliveries, driven end to end against a fake eth_wallet_backend,
// tx_sender_module and intents_module (fakes/logos_sdk.h). An answer to intents_module reports
// what already happened, so it has to arrive, and the app may close at any point of it.
#include <QtTest>

#include "logos_sdk.h"
#include "eth_wallet_ui_backend.h"

namespace {
QJsonObject parse(const QString &s) { return QJsonDocument::fromJson(s.toUtf8()).object(); }
const QString kAccount = QStringLiteral("0x1111111111111111111111111111111111111111");
const QString kNetworks = QStringLiteral(
    "{\"ok\":true,\"scope\":\"testnets\",\"networks\":[{\"chainId\":11155111,\"name\":\"Sepolia\",\"testnet\":true}]}");
// A request another app may send: one call, a purpose.
const QString kSend = QStringLiteral(
    "{\"calls\":[{\"to\":\"0x2222222222222222222222222222222222222222\",\"value\":\"1\"}],\"purpose\":\"pay\"}");
const QString kIntent = QStringLiteral("evm.transactions.send");
}

class BackendTest : public QObject {
    Q_OBJECT

    LogosModules *m = nullptr;
    EthWalletUiBackend *b = nullptr;
    bool finished = false;
    int finishes = 0;

    FakeWalletBackend &wallet() { return m->eth_wallet_backend; }
    FakeIntents &intents() { return m->intents; }
    void start() {
        b->_logosCoreSetLogosModulesPtr_(m);
        b->_logosCoreSetUnloadFinished_([this] { finished = true; ++finishes; });
        b->_logosCoreSetContext_({}, {}, {});
        QCOMPARE(b->selectedAccount(), kAccount);
    }
    int unload() { return int(b->_logosCoreAboutToUnload_()); }
    static int async() { return int(LogosShutdown::Asynchronous); }
    // The answers sent for `dispatch`, as their error codes ("ok" for an ok one).
    QStringList answersTo(const QString &dispatch) const {
        QStringList out;
        for (const FakeIntents::Respond &r : m->intents.responds)
            if (r.dispatch == dispatch) out << (r.ok ? QStringLiteral("ok") : r.error);
        return out;
    }
    // A delivery the backend refuses at once (no calls): its answer goes out on the next turn.
    void refusedDelivery(const QString &dispatch, const QString &code = QStringLiteral("bad_request")) {
        QCOMPARE(b->deliver(dispatch, kIntent, "{}", "probe_backend"), QStringLiteral("{\"ok\":true}"));
        QTRY_COMPARE_WITH_TIMEOUT(answersTo(dispatch), QStringList{code}, 5000);
    }
    // A delivery under review on screen.
    void reviewed(const QString &dispatch) {
        QCOMPARE(b->deliver(dispatch, kIntent, kSend, "probe_backend"), QStringLiteral("{\"ok\":true}"));
        QTRY_COMPARE_WITH_TIMEOUT(parse(b->intentSendJson()).value("requestId").toString(), dispatch, 5000);
    }

private slots:
    void init() {
        m = new LogosModules;
        b = new EthWalletUiBackend;
        finished = false;
        finishes = 0;
        wallet().answer("list_networks", kNetworks);
        wallet().answer("list_accounts", QStringLiteral("{\"ok\":true,\"accounts\":[\"%1\"]}").arg(kAccount));
        wallet().answer("list_contacts", "{\"ok\":true,\"contacts\":[]}");
    }
    void cleanup() {
        delete b;
        delete m;
    }

    // ---- unloading waits for every delivery it took, until its answer's call has returned ----

    // Taken, its review not yet put up: the unload answers it cancelled and waits for that. It
    // used to know nothing of it, return Synchronous, and the review went up in a closing app.
    void anUnloadRightAfterADeliveryAnswersIt() {
        start();
        QCOMPARE(b->deliver("d1", kIntent, kSend, "probe_backend"), QStringLiteral("{\"ok\":true}"));
        QCOMPARE(unload(), async());
        QVERIFY(!finished);
        QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
        QCOMPARE(answersTo("d1"), QStringList{"cancelled"});
        QCOMPARE(b->intentSendJson(), QString());
    }

    // An answer already sent: the unload waits until intents_module has replied to it. It used to
    // return Synchronous with the answer still on its way.
    void anUnloadWaitsForAnAnswerInFlight() {
        start();
        intents().holdResponds = true;
        refusedDelivery("d2");
        QCOMPARE(unload(), async());
        QTest::qWait(300);
        QVERIFY(!finished);
        intents().releaseResponds();
        QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    }

    // An answer whose call failed and waits to be sent again goes out at once, on the unload's
    // short budget, and the unload waits for it.
    void anUnloadSendsAnAnswerWaitingToBeRetried() {
        start();
        intents().replies = {FakeIntents::Fail};
        refusedDelivery("d3");
        QTest::qWait(100);  // its reply: no answer, sent again in 2 s
        QCOMPARE(unload(), async());
        QTRY_VERIFY_WITH_TIMEOUT(finished, 1500);
        QCOMPARE(answersTo("d3"), (QStringList{"bad_request", "bad_request"}));
        QCOMPARE(intents().responds.last().timeoutMs, 2000);
    }

    // A delivery arriving while an asynchronous unload runs is taken, answered cancelled, and
    // waited for: refused ({"ok":false}), intents_module would keep its asker waiting for its
    // backstop. It used to open a review in the closing app, answered never.
    void aDeliveryDuringAnUnloadIsAnsweredAndWaitedFor() {
        start();
        intents().holdResponds = true;
        refusedDelivery("d4");
        QCOMPARE(unload(), async());
        QCOMPARE(b->deliver("d5", kIntent, kSend, "probe_backend"), QStringLiteral("{\"ok\":true}"));
        QTRY_COMPARE_WITH_TIMEOUT(answersTo("d5"), QStringList{"cancelled"}, 5000);
        QCOMPARE(intents().responds.last().timeoutMs, 2000);
        QCOMPARE(b->intentSendJson(), QString());
        intents().releaseFirstRespond();  // d4's reply: d5's is still out
        QTest::qWait(200);
        QVERIFY(!finished);
        intents().releaseResponds();
        QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    }

    // Several at once: the review on screen, an answer in flight and one just taken are each
    // answered, once, and the unload ends after the last of their replies.
    void severalDeliveriesAtUnloadAreEachAnswered() {
        start();
        reviewed("d8");
        intents().holdResponds = true;
        refusedDelivery("d9");
        QCOMPARE(b->deliver("d10", kIntent, kSend, "probe_backend"), QStringLiteral("{\"ok\":true}"));
        QCOMPARE(unload(), async());
        QTRY_COMPARE_WITH_TIMEOUT(intents().responds.size(), 3, 5000);
        QCOMPARE(answersTo("d8"), QStringList{"cancelled"});
        QCOMPARE(answersTo("d9"), QStringList{"bad_request"});
        QCOMPARE(answersTo("d10"), QStringList{"cancelled"});
        QTest::qWait(200);
        QVERIFY(!finished);
        intents().releaseResponds();
        QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
        QCOMPARE(intents().responds.size(), 3);
    }

    // ---- nothing new starts once the app is closing ----

    // The send poll, the verdict poll and the others stop: a tick after the unload began used to
    // read on, and a settled send's refresh went out to every module.
    void noPollRunsDuringTheUnload() {
        start();
        wallet().answer("send", "{\"ok\":true,\"requestId\":\"r1\",\"handle\":\"h1\"}");
        wallet().answer("send_status", "{\"ok\":true,\"status\":\"awaitingApproval\",\"final\":false}");
        b->submitSend("{\"to\":\"0x2222222222222222222222222222222222222222\",\"value\":\"1\"}");
        QCOMPARE(b->pendingRequestId(), QStringLiteral("r1"));
        QTRY_VERIFY_WITH_TIMEOUT(wallet().count("send_status") > 0, 5000);
        intents().holdResponds = true;
        refusedDelivery("d20", "failed");  // busy: holds the unload open
        QCOMPARE(unload(), async());
        const int before = wallet().calls.size();
        QTest::qWait(5500);
        QStringList after;
        for (int i = before; i < wallet().calls.size(); ++i) after << wallet().calls.at(i).method;
        QCOMPARE(after, QStringList());
        intents().releaseResponds();
        QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    }

    // Events from eth_wallet_backend, and the view's own slots, start nothing either.
    void eventsAndSlotsStartNothingDuringTheUnload() {
        start();
        intents().holdResponds = true;
        refusedDelivery("d21");
        QCOMPARE(unload(), async());
        const int before = wallet().calls.size();
        const int senderBefore = m->tx_sender_module.calls.size();
        wallet().balancesUpdated(QString());
        wallet().accountsChanged(1);
        wallet().networksChanged(1);
        wallet().txStatusChanged(QStringLiteral("0xaa"));
        wallet().sendStatusChanged(QStringLiteral("r1"));
        b->refresh();
        b->selectChain(1);
        b->refreshAccounts();
        b->refreshPending();
        b->refreshVerifiedProxy();
        b->submitSend("{\"to\":\"0x2222222222222222222222222222222222222222\",\"value\":\"1\"}");
        b->quote("{\"to\":\"0x2222222222222222222222222222222222222222\",\"value\":\"1\"}");
        b->askManageAccounts();
        QTest::qWait(300);
        QStringList after;
        for (int i = before; i < wallet().calls.size(); ++i) after << wallet().calls.at(i).method;
        QCOMPARE(after, QStringList());
        QCOMPARE(m->tx_sender_module.calls.size(), senderBefore);
        QCOMPARE(intents().requests, QStringList());
    }

    // A Send pressed as the app closes sends nothing, and still ends the view's wait: the review
    // waits for sendSubmitting to come down, which a refusal before it went up never said.
    void aSendRefusedAsTheAppClosesEndsTheViewsWait() {
        start();
        intents().holdResponds = true;
        refusedDelivery("d24");
        QCOMPARE(unload(), async());
        QSignalSpy submitting(b, SIGNAL(sendSubmittingChanged(bool)));
        b->submitSend("{\"to\":\"0x2222222222222222222222222222222222222222\",\"value\":\"1\"}");
        QCOMPARE(submitting.size(), 2);
        QCOMPARE(submitting.at(0).at(0).toBool(), true);
        QCOMPARE(submitting.at(1).at(0).toBool(), false);
        QCOMPARE(b->sendSubmitting(), false);
        QCOMPARE(wallet().count("send"), 0);
    }

    // A refresh whose read is out when the unload begins goes no further.
    void aReadOutWhenTheUnloadBeginsGoesNoFurther() {
        start();
        intents().holdResponds = true;
        refusedDelivery("d22");
        int before = -1, shutdown = -1;
        wallet().answers["list_networks"] = [this, &before, &shutdown](const QVariantList &) {
            if (before < 0) {
                shutdown = unload();
                before = wallet().calls.size();
            }
            return kNetworks;
        };
        b->refresh();
        QCOMPARE(shutdown, async());
        QTest::qWait(300);
        QStringList after;
        for (int i = before; i < wallet().calls.size(); ++i) after << wallet().calls.at(i).method;
        QCOMPARE(after, QStringList());
    }

    // The sender takes a send after the app began closing, its review already answered: it is
    // withdrawn without a synchronous call, and the unload waits for that withdrawal.
    void aSendTakenDuringTheUnloadIsWithdrawnAndWaitedFor() {
        start();
        reviewed("d23");
        m->tx_sender_module.answer("prepare", "{\"ok\":true,\"maxFee\":\"1\"}");
        QTRY_VERIFY_WITH_TIMEOUT(parse(b->intentSendJson()).contains("fee"), 5000);
        m->tx_sender_module.hold << QStringLiteral("send");
        m->tx_sender_module.answer("send", "{\"ok\":true,\"requestId\":\"r9\",\"handle\":\"h9\"}");
        b->acceptIntentSend("d23");
        QCOMPARE(m->tx_sender_module.count("send"), 1);
        wallet().hold << QStringLiteral("cancel_send_async");
        QCOMPARE(unload(), async());
        QTRY_COMPARE_WITH_TIMEOUT(answersTo("d23"), QStringList{"timeout"}, 5000);
        m->tx_sender_module.release();
        QTRY_COMPARE_WITH_TIMEOUT(wallet().count("cancel_send_async"), 1, 5000);
        QCOMPARE(wallet().count("cancel_send"), 0);
        QTest::qWait(200);
        QVERIFY(!finished);
        wallet().release();
        QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
    }

    // ---- reads: one at a time, and an older reply never lands over a newer one ----

    // A status read that takes longer than the poll's 1.5 s: the next tick used to send a second
    // one from inside the first's wait, and the event did too.
    void theSendPollReadsOneAtATime() {
        start();
        wallet().answer("send", "{\"ok\":true,\"requestId\":\"r2\",\"handle\":\"h2\"}");
        int reads = 0;
        wallet().answers["send_status"] = [this, &reads](const QVariantList &) {
            if (++reads == 1) {
                wallet().sendStatusChanged(QStringLiteral("r2"));
                QTest::qWait(2000);  // a synchronous call's own event loop, past the next tick
            }
            return QStringLiteral("{\"ok\":true,\"status\":\"awaitingApproval\",\"final\":false}");
        };
        b->submitSend("{\"to\":\"0x2222222222222222222222222222222222222222\",\"value\":\"1\"}");
        QTRY_VERIFY_WITH_TIMEOUT(wallet().count("send_status") >= 2, 10000);
        QCOMPARE(wallet().most.value("send_status"), 1);
        QCOMPARE(b->pendingRequestId(), QStringLiteral("r2"));
    }

    // The address book read while the person saves a contact: the read that started first
    // answers last, with the book as it was, and used to put it back over the saved one.
    void anOlderAddressBookReadDoesNotUndoASave() {
        start();
        const QString before = QStringLiteral("{\"ok\":true,\"contacts\":[]}");
        const QString saved = QStringLiteral("{\"ok\":true,\"contacts\":[{\"address\":\"0x3333333333333333333333333333333333333333\",\"name\":\"Ann\"}]}");
        bool stored = false, savedOk = false;
        int reads = 0;
        wallet().answers["list_contacts"] = [&](const QVariantList &) -> QString {
            if (++reads == 1) {
                savedOk = b->saveContact(QStringLiteral("0x3333333333333333333333333333333333333333"), QStringLiteral("Ann"));
                return before;  // read before the save was stored
            }
            return stored ? saved : before;
        };
        wallet().answers["save_contact"] = [&](const QVariantList &) {
            stored = true;
            return QStringLiteral("{\"ok\":true}");
        };
        b->refresh();
        QVERIFY(savedOk);
        QCOMPARE(reads, 2);
        QCOMPARE(parse(QStringLiteral("{\"c\":%1}").arg(b->contactsJson())).value("c").toArray().size(), 1);
    }

    // ---- answers outside an unload, unchanged ----

    // An answer whose call got no reply is sent again, three tries in all; a refusal is final.
    void anAnswerIsSentAgainUpToThreeTimes() {
        start();
        intents().replies = {FakeIntents::Fail, FakeIntents::Fail, FakeIntents::Fail, FakeIntents::Fail};
        refusedDelivery("d11");
        QTRY_COMPARE_WITH_TIMEOUT(answersTo("d11").size(), 3, 10000);
        QTest::qWait(4500);
        QCOMPARE(answersTo("d11").size(), 3);
        QCOMPARE(unload(), int(LogosShutdown::Synchronous));
    }

    // intents_module started over: the review it dropped and the answer waiting to be sent again
    // are nobody's any more, and don't hold the unload.
    void whatARestartDropsDoesNotHoldTheUnload() {
        start();
        reviewed("d12");
        intents().replies = {FakeIntents::Fail};
        refusedDelivery("d13");
        QTest::qWait(100);
        intents().subscription(logos::SubStatus::Armed, 2);
        QTRY_COMPARE_WITH_TIMEOUT(b->intentSendJson(), QString(), 5000);
        QCOMPARE(unload(), int(LogosShutdown::Synchronous));
        QTest::qWait(2500);
        QCOMPARE(answersTo("d13").size(), 1);
        QCOMPARE(answersTo("d12"), QStringList());
    }

    // Nothing held: the unload is done at once. A delivery after that is refused: the host may
    // tear the backend down before an answer queued for it goes out.
    void anIdleUnloadIsSynchronousAndRefusesWhatFollows() {
        start();
        QCOMPARE(unload(), int(LogosShutdown::Synchronous));
        QCOMPARE(b->deliver("d14", kIntent, kSend, "probe_backend"), QStringLiteral("{\"ok\":false}"));
        QTest::qWait(200);
        QCOMPARE(intents().responds.size(), 0);
        QCOMPARE(b->intentSendJson(), QString());
        QCOMPARE(finishes, 1);
    }

    // The same once an asynchronous unload has finished with its last answer's reply: until the
    // host acts on unloadFinished(), a delivery could still arrive, and is refused.
    void aDeliveryAfterTheUnloadFinishedIsRefused() {
        start();
        intents().holdResponds = true;
        refusedDelivery("d15");
        QCOMPARE(unload(), async());
        intents().releaseResponds();
        QTRY_VERIFY_WITH_TIMEOUT(finished, 5000);
        QCOMPARE(b->deliver("d16", kIntent, kSend, "probe_backend"), QStringLiteral("{\"ok\":false}"));
        QTest::qWait(200);
        QCOMPARE(answersTo("d16"), QStringList());
        QCOMPARE(finishes, 1);
    }
};

QTEST_GUILESS_MAIN(BackendTest)
#include "backend_test.moc"
