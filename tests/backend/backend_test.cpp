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
    void refusedDelivery(const QString &dispatch) {
        QCOMPARE(b->deliver(dispatch, kIntent, "{}", "probe_backend"), QStringLiteral("{\"ok\":true}"));
        QTRY_COMPARE_WITH_TIMEOUT(answersTo(dispatch), QStringList{"bad_request"}, 5000);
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
