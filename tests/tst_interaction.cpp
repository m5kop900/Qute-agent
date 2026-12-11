// Questions, forms and permissions answered inside the overlay (InteractionState), including the HTTP they produce.
// The logic tests feed events straight in; the "wire" tests run a real OpenCodeClient against the in-process mock
// server and assert what was actually sent (method, path, body) and how the card reacts to the answer.
#include "agentstate.h"
#include "appconfig.h"
#include "conversationmodel.h"
#include "interactionstate.h"
#include "opencodeclient.h"

#include "mockopencodeserver.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

static QJsonObject J(const char *s) { return QJsonDocument::fromJson(QByteArray(s)).object(); }

static const char *kQuestion = R"({"id":"que_1","sessionID":"ses_mock","questions":[
  {"question":"Which database?","header":"Database","options":[
     {"label":"SQLite","description":"embedded"},{"label":"Postgres","description":"server"},{"label":"MySQL","description":"server"}]},
  {"question":"Which extras?","header":"Extras","multiple":true,"options":[
     {"label":"Migrations","description":"schema changes"},{"label":"Seeds","description":"sample rows"}]}],
  "tool":{"messageID":"msg_1","callID":"call_1"}})";

static const char *kForm = R"({"id":"frm_1","sessionID":"ses_mock","title":"Deploy settings","mode":"form","fields":[
  {"key":"name","type":"string","title":"Name","required":true,"minLength":3},
  {"key":"count","type":"integer","title":"Replicas","minimum":1,"maximum":5,"default":2},
  {"key":"email","type":"string","title":"Contact","format":"email"},
  {"key":"env","type":"string","title":"Environment","options":[{"value":"dev","label":"Dev"},{"value":"prod","label":"Prod"}],"custom":true},
  {"key":"tls","type":"boolean","title":"Use TLS","default":false},
  {"key":"cert","type":"string","title":"Certificate","when":[{"key":"tls","op":"eq","value":true}],"required":true},
  {"key":"tags","type":"multiselect","title":"Tags","minItems":1,"maxItems":2,"options":[{"value":"a","label":"A"},{"value":"b","label":"B"},{"value":"c","label":"C"}]}]})";

class TstInteraction : public QObject {
    Q_OBJECT

    struct Rig {
        MockOpenCodeServer server;
        AppConfig config;
        OpenCodeClient *client = nullptr;
        InteractionState *interactions = nullptr;
        AgentState *agent = nullptr;
        ~Rig() { delete interactions; delete agent; delete client; }
    };

    // A connected V2 client with a session, the way the overlay runs.
    static void connectRig(Rig &r)
    {
        QVERIFY(r.server.start());
        r.server.setEventFrames({QStringLiteral(R"({"type":"server.connected","properties":{}})")});
        r.server.setJson("/api/command", QByteArray(R"({"data":[]})"));
        r.server.setJson("/api/model", QByteArray(R"({"data":[]})"));
        r.server.setJson("/api/model/default", QByteArray(R"({"data":{}})"));
        r.server.setJson("/api/agent", QByteArray(R"({"data":[]})"));
        r.server.setJson("/api/session/ses_mock", QByteArray(R"({"data":{"id":"ses_mock"}})"));
        r.server.setJson("/api/session/ses_mock/question", QByteArray(R"({"data":[]})"));
        r.server.setJson("/api/session/ses_mock/form", QByteArray(R"({"data":[]})"));
        r.server.setJson("/api/permission/request", QByteArray(R"({"data":[]})"));
        r.config.setServerUrl(r.server.baseUrl());
        r.config.setServerPassword(QString());
        r.config.setApiFlavor(QStringLiteral("v2"));
        r.config.setAutoStartServer(false);
        r.config.setLastSessionId(QStringLiteral("ses_mock"));
        r.client = new OpenCodeClient(&r.config);
        r.interactions = new InteractionState(r.client);
        r.agent = new AgentState;
        connect(r.client, &OpenCodeClient::serverEvent, r.agent, &AgentState::handleEvent);
        connect(r.client, &OpenCodeClient::connectedChanged, r.agent, &AgentState::setConnected);
        r.client->start();
        QTRY_COMPARE_WITH_TIMEOUT(r.client->sessionId(), QStringLiteral("ses_mock"), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(r.client->connected(), 5000);
        QTest::qWait(150);                    // let the first refresh() answers arrive
        r.server.clearRequests();
    }

    static bool sent(const MockOpenCodeServer &s, const QString &method, const QString &path, const QByteArray &bodyHas = {})
    {
        for (const auto &q : s.requests())
            if (q.method == method && q.path.left(q.path.indexOf('?')) == path && q.body.contains(bodyHas))
                return true;
        return false;
    }

    static QByteArray lastBody(const MockOpenCodeServer &s, const QString &path)
    {
        QByteArray b;
        for (const auto &q : s.requests())
            if (q.path.left(q.path.indexOf('?')) == path) b = q.body;
        return b;
    }

private slots:
    // ---- pure helpers --------------------------------------------------------------------------------------------
    void v2EventNamesAreNormalized()
    {
        QCOMPARE(OpenCodeClient::normalizeEventType("question.v2.asked"), QString("question.asked"));
        QCOMPARE(OpenCodeClient::normalizeEventType("permission.v2.replied"), QString("permission.replied"));
        QCOMPARE(OpenCodeClient::normalizeEventType("session.text.delta"), QString("session.text.delta"));
    }

    void apiErrorsAreParsedAndClassified()
    {
        const auto e = OpenCodeClient::parseApiError(R"({"_tag":"FormInvalidAnswerError","id":"frm_1","message":"count must be <= 5"})");
        QCOMPARE(e.tag, QString("FormInvalidAnswerError"));
        QCOMPARE(e.message, QString("count must be <= 5"));
        QVERIFY(!OpenCodeClient::isSettledError(400, e));                 // wrong answer: keep the form open
        QVERIFY(OpenCodeClient::isSettledError(409, {}));
        QVERIFY(OpenCodeClient::isSettledError(404, OpenCodeClient::parseApiError(R"({"_tag":"QuestionNotFoundError","message":"x"})")));
        QVERIFY(!OpenCodeClient::isSettledError(404, OpenCodeClient::parseApiError(R"({"error":"not found"})")));   // unknown route
    }

    // ---- questions: logic ----------------------------------------------------------------------------------------
    void questionShowsDescriptionsAndNavigatesKeepingDrafts()
    {
        AppConfig config;
        OpenCodeClient client(&config);
        InteractionState s(&client);
        s.handleEvent("question.asked", J(kQuestion));
        QVERIFY(s.active());
        QCOMPARE(s.kind(), QString("question"));
        QCOMPARE(s.questionCount(), 2);
        QCOMPARE(s.title(), QString("Database"));
        const QVariantList opts = s.question().value("options").toList();
        QCOMPARE(opts.size(), 3);
        QCOMPARE(opts.at(1).toMap().value("description").toString(), QString("server"));
        QVERIFY(!s.canSubmit());

        s.toggleOption(1);                                                     // Postgres
        QVERIFY(s.questionStates().at(0).toBool());
        s.next();
        QCOMPARE(s.questionIndex(), 1);
        QCOMPARE(s.title(), QString("Extras"));
        s.toggleOption(0);
        s.toggleOption(1);                                                     // multiple: both stay selected
        s.back();
        QCOMPARE(s.questionIndex(), 0);
        QVERIFY(s.question().value("options").toList().at(1).toMap().value("selected").toBool());   // draft kept
        QVERIFY(s.canSubmit());
    }

    void singleChoiceReplacesThePickAndTypedAnswerReplacesBoth()
    {
        AppConfig config;
        OpenCodeClient client(&config);
        InteractionState s(&client);
        s.handleEvent("question.asked", J(kQuestion));
        s.toggleOption(0);
        s.toggleOption(2);                                                     // single choice: replaces SQLite
        auto opts = s.question().value("options").toList();
        QVERIFY(!opts.at(0).toMap().value("selected").toBool());
        QVERIFY(opts.at(2).toMap().value("selected").toBool());
        s.toggleOption(2);                                                     // toggling the pick again clears it
        QVERIFY(!s.question().value("answered").toBool());
        s.toggleOption(0);
        s.setCustomText("CockroachDB");                                        // typing replaces the picked option
        opts = s.question().value("options").toList();
        QVERIFY(!opts.at(0).toMap().value("selected").toBool());
        QVERIFY(s.question().value("answered").toBool());
        s.toggleOption(1);                                                     // picking replaces the typed answer
        QCOMPARE(s.question().value("customText").toString(), QString());
    }

    void customAnswerDisabledIsIgnored()
    {
        AppConfig config;
        OpenCodeClient client(&config);
        InteractionState s(&client);
        s.handleEvent("question.asked", J(R"({"id":"que_2","sessionID":"ses_mock","questions":[
            {"question":"Sure?","header":"Confirm","custom":false,"options":[{"label":"Yes","description":""},{"label":"No","description":""}]}]})"));
        s.setCustomText("maybe");
        QVERIFY(!s.question().value("answered").toBool());
    }

    // ---- questions: over the wire --------------------------------------------------------------------------------
    void questionAnswersAreSentPerQuestionAndTheCardClears()
    {
        Rig r;
        connectRig(r);
        r.server.setJson("/api/session/ses_mock/question/que_1/reply", QByteArray(), 204);
        r.client->injectEvent("question.asked", J(kQuestion));
        QCOMPARE(r.agent->requestKind(), QString("question"));                // the sprite waits too
        QCOMPARE(r.agent->stateName(), QString("waiting"));

        r.interactions->submit();                                              // nothing answered yet: nothing is sent
        QVERIFY(!r.interactions->error().isEmpty());
        QVERIFY(r.server.requests().isEmpty());

        r.interactions->goTo(0);
        r.interactions->toggleOption(2);                                       // MySQL
        r.interactions->goTo(1);
        r.interactions->toggleOption(1);                                       // Seeds
        r.interactions->setCustomText("Fixtures");                             // + a typed extra (multiple)
        QVERIFY(r.interactions->canSubmit());
        r.interactions->submit();
        QVERIFY(r.interactions->busy());

        QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->active(), 5000);
        QVERIFY(sent(r.server, "POST", "/api/session/ses_mock/question/que_1/reply"));
        const QJsonObject body = QJsonDocument::fromJson(lastBody(r.server, "/api/session/ses_mock/question/que_1/reply")).object();
        QCOMPARE(body.value("answers").toArray().size(), 2);
        QCOMPARE(body.value("answers").toArray().at(0).toArray().at(0).toString(), QString("MySQL"));
        QCOMPARE(body.value("answers").toArray().at(1).toArray().at(0).toString(), QString("Seeds"));
        QCOMPARE(body.value("answers").toArray().at(1).toArray().at(1).toString(), QString("Fixtures"));
        QCOMPARE(r.agent->stateName(), QString("thinking"));                  // the agent continues
    }

    void questionDismissPostsReject()
    {
        Rig r;
        connectRig(r);
        r.server.setJson("/api/session/ses_mock/question/que_1/reject", QByteArray(), 204);
        r.client->injectEvent("question.v2.asked", J(kQuestion));              // the ".v2." event name works too
        QVERIFY(r.interactions->active());
        r.interactions->reject();
        QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->active(), 5000);
        QVERIFY(sent(r.server, "POST", "/api/session/ses_mock/question/que_1/reject"));
    }

    void failedQuestionReplyKeepsTheCardAndSaysWhy()
    {
        Rig r;
        connectRig(r);
        r.server.setJson("/api/session/ses_mock/question/que_1/reply",
                         QByteArray(R"({"_tag":"InvalidRequestError","message":"answers do not match the questions"})"), 400);
        r.client->injectEvent("question.asked", J(kQuestion));
        r.interactions->toggleOption(0);
        r.interactions->goTo(1);
        r.interactions->toggleOption(0);
        r.interactions->submit();
        QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->busy(), 5000);
        QVERIFY(r.interactions->active());                                     // still there: the user can retry
        QCOMPARE(r.interactions->error(), QString("answers do not match the questions"));
        QVERIFY(r.interactions->canSubmit());
    }

    void answeredElsewhereDropsTheCard()
    {
        Rig r;
        connectRig(r);
        r.server.setJson("/api/session/ses_mock/question/que_1/reply",
                         QByteArray(R"({"_tag":"QuestionNotFoundError","requestID":"que_1","message":"gone"})"), 404);
        r.client->injectEvent("question.asked", J(kQuestion));
        r.interactions->toggleOption(0);
        r.interactions->goTo(1);
        r.interactions->toggleOption(0);
        r.interactions->submit();
        QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->active(), 5000);
        QCOMPARE(r.agent->stateName(), QString("thinking"));
    }

    // ---- permissions ---------------------------------------------------------------------------------------------
    void permissionShowsActionResourcesAndMetadata()
    {
        AppConfig config;
        OpenCodeClient client(&config);
        InteractionState s(&client);
        s.handleEvent("permission.asked", J(R"({"id":"per_1","sessionID":"ses_mock","action":"bash","resources":["rm -rf build","ls"],
            "message":"Run a shell command","metadata":{"cwd":"/p","timeout":30},"source":{"type":"tool","messageID":"m","callID":"c1"}})"));
        QCOMPARE(s.kind(), QString("permission"));
        const QVariantMap p = s.permission();
        QCOMPARE(p.value("action").toString(), QString("bash"));
        QCOMPARE(p.value("message").toString(), QString("Run a shell command"));
        QCOMPARE(p.value("resources").toStringList(), (QStringList{"rm -rf build", "ls"}));
        QCOMPARE(p.value("details").toList().size(), 2);
        QVERIFY(!s.canSubmit());                                               // a permission is answered with buttons
    }

    void permissionsQueueInArrivalOrder()
    {
        AppConfig config;
        OpenCodeClient client(&config);
        InteractionState s(&client);
        s.handleEvent("permission.asked", J(R"({"id":"per_1","sessionID":"s","action":"edit"})"));
        s.handleEvent("question.asked", J(kQuestion));
        QCOMPARE(s.pendingCount(), 2);
        QCOMPARE(s.requestId(), QString("per_1"));
        s.handleEvent("permission.replied", J(R"({"id":"per_1"})"));
        QCOMPARE(s.requestId(), QString("que_1"));                             // the next one comes up
        s.handleEvent("question.rejected", J(R"({"id":"que_1"})"));
        QVERIFY(!s.active());
    }

    void permissionReplyUsesTheDocumentedBodyAndTheSessionThatAsked()
    {
        Rig r;
        connectRig(r);
        r.server.setJson("/api/session/ses_mock/permission/per_1/reply", QByteArray(), 204);
        r.client->injectEvent("permission.asked", J(R"({"id":"per_1","sessionID":"ses_mock","action":"bash","resources":["ls"]})"));
        QCOMPARE(r.agent->requestKind(), QString("permission"));
        r.interactions->allowOnce();
        QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->active(), 5000);
        QCOMPARE(lastBody(r.server, "/api/session/ses_mock/permission/per_1/reply"), QByteArray(R"({"reply":"once"})"));
        QCOMPARE(r.agent->stateName(), QString("thinking"));
    }

    void permissionReplyFallsBackToTheOlderBodyThenReportsFailure()
    {
        Rig r;
        connectRig(r);
        r.server.setJson("/api/session/ses_mock/permission/per_2/reply", QByteArray(R"({"error":"bad body"})"), 400);
        r.client->injectEvent("permission.asked", J(R"({"id":"per_2","sessionID":"ses_mock","action":"edit"})"));
        r.interactions->reject();
        QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->busy(), 5000);
        QVERIFY(sent(r.server, "POST", "/api/session/ses_mock/permission/per_2/reply", R"({"reply":"reject"})"));
        QVERIFY(sent(r.server, "POST", "/api/session/ses_mock/permission/per_2/reply", R"({"decision":"reject"})"));
        QVERIFY(r.interactions->active());                                     // never silently approved or dropped
        QVERIFY(!r.interactions->error().isEmpty());
    }

    void subagentPermissionIsAnsweredInItsOwnSession()
    {
        Rig r;
        connectRig(r);
        r.server.setJson("/api/session/ses_child/permission/per_3/reply", QByteArray(), 204);
        r.client->injectEvent("session.created", J(R"({"sessionID":"ses_child","info":{"id":"ses_child","parentID":"ses_mock"}})"));
        r.client->injectEvent("permission.asked", J(R"({"id":"per_3","sessionID":"ses_child","action":"bash"})"));
        QVERIFY(r.interactions->fromSubagent());
        r.interactions->allowAlways();
        QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->active(), 5000);
        QVERIFY(sent(r.server, "POST", "/api/session/ses_child/permission/per_3/reply", R"("always")"));
        QVERIFY(!sent(r.server, "POST", "/api/session/ses_mock/permission/per_3/reply"));
    }

    void eventsOfOtherSessionsDoNotReachTheCard()
    {
        Rig r;
        connectRig(r);
        r.client->injectEvent("permission.asked", J(R"({"id":"per_x","sessionID":"ses_unrelated","action":"bash"})"));
        r.client->injectEvent("question.asked", J(R"({"id":"que_x","sessionID":"ses_unrelated","questions":[{"question":"?","header":"h","options":[]}]})"));
        QVERIFY(!r.interactions->active());
        QCOMPARE(r.agent->stateName(), QString("idle"));
    }

    // ---- forms: logic --------------------------------------------------------------------------------------------
    void formFieldsFollowTheirWhenConditions()
    {
        AppConfig config;
        OpenCodeClient client(&config);
        InteractionState s(&client);
        s.handleEvent("form.created", J(kForm));
        QCOMPARE(s.kind(), QString("form"));
        QCOMPARE(s.title(), QString("Deploy settings"));
        auto keys = [&] { QStringList k; for (const auto &f : s.fields()) k << f.toMap().value("key").toString(); return k; };
        QVERIFY(!keys().contains("cert"));                                     // hidden until TLS is on
        s.setFieldBool("tls", true);
        QVERIFY(keys().contains("cert"));
        s.setFieldBool("tls", false);
        QVERIFY(!keys().contains("cert"));
        QCOMPARE(s.fields().at(1).toMap().value("text").toString(), QString("2"));   // default applied
    }

    void formValidationMessagesAppearAfterTheFirstSubmit()
    {
        AppConfig config;
        OpenCodeClient client(&config);
        InteractionState s(&client);
        s.handleEvent("form.created", J(kForm));
        QVERIFY(s.fields().at(0).toMap().value("error").toString().isEmpty());      // not nagging before submit
        s.submit();                                                                  // "name" is required
        QVERIFY(s.error().contains("Name"));
        QVERIFY(!s.fields().at(0).toMap().value("error").toString().isEmpty());
        QVERIFY(!s.busy());                                                          // nothing was sent
    }

    void fieldValidatorCoversTheSchema()
    {
        const auto F = [](const char *s) { return J(s); };
        QVERIFY(!InteractionState::validateField(F(R"({"key":"n","type":"integer","minimum":1,"maximum":5})"), "9", "").isEmpty());
        QVERIFY(!InteractionState::validateField(F(R"({"key":"n","type":"integer"})"), "2.5", "").isEmpty());
        QVERIFY(InteractionState::validateField(F(R"({"key":"n","type":"integer","minimum":1})"), "3", "").isEmpty());
        QVERIFY(!InteractionState::validateField(F(R"({"key":"n","type":"number"})"), "abc", "").isEmpty());
        QVERIFY(!InteractionState::validateField(F(R"({"key":"e","type":"string","format":"email"})"), "nope", "").isEmpty());
        QVERIFY(InteractionState::validateField(F(R"({"key":"e","type":"string","format":"email"})"), "a@b.co", "").isEmpty());
        QVERIFY(!InteractionState::validateField(F(R"({"key":"d","type":"string","format":"date"})"), "2026-13-40", "").isEmpty());
        QVERIFY(!InteractionState::validateField(F(R"({"key":"u","type":"string","format":"uri"})"), "just words", "").isEmpty());
        QVERIFY(!InteractionState::validateField(F(R"({"key":"p","type":"string","pattern":"^[a-z]+$"})"), "ABC", "").isEmpty());
        QVERIFY(!InteractionState::validateField(F(R"({"key":"m","type":"multiselect","minItems":2,"options":[]})"), QStringList{"a"}, "").isEmpty());
        QVERIFY(!InteractionState::validateField(F(R"({"key":"m","type":"multiselect","maxItems":1,"options":[]})"), QStringList{"a", "b"}, "").isEmpty());
        QVERIFY(!InteractionState::validateField(F(R"({"key":"s","type":"string","options":[{"value":"x","label":"X"}]})"), "y", "").isEmpty());
        QVERIFY(InteractionState::validateField(F(R"({"key":"s","type":"string","custom":true,"options":[{"value":"x","label":"X"}]})"), "", "anything").isEmpty());
        QVERIFY(InteractionState::validateField(F(R"({"key":"o","type":"string"})"), "", "").isEmpty());   // optional + empty
    }

    // ---- forms: over the wire ------------------------------------------------------------------------------------
    void formAnswerShapeAndServerSideRejection()
    {
        Rig r;
        connectRig(r);
        const QString reply = "/api/session/ses_mock/form/frm_1/reply";
        r.server.setJson(reply, QByteArray(R"({"_tag":"FormInvalidAnswerError","id":"frm_1","message":"Replicas: too many"})"), 400);
        r.client->injectEvent("form.created", J(kForm));
        QCOMPARE(r.agent->requestKind(), QString("form"));

        r.interactions->setFieldText("name", "web");
        r.interactions->setFieldText("count", "4");
        r.interactions->setFieldText("email", "ops@example.com");
        r.interactions->selectFieldOption("env", "prod");
        r.interactions->setFieldBool("tls", true);
        r.interactions->setFieldText("cert", "/etc/cert.pem");
        r.interactions->toggleFieldOption("tags", "a");
        r.interactions->toggleFieldOption("tags", "c");
        r.interactions->submit();
        QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->busy() && !r.interactions->error().isEmpty(), 5000);
        QCOMPARE(r.interactions->error(), QString("Replicas: too many"));          // the server's message, form stays open
        QVERIFY(r.interactions->active());

        const QJsonObject answer = QJsonDocument::fromJson(lastBody(r.server, reply)).object().value("answer").toObject();
        QCOMPARE(answer.value("name").toString(), QString("web"));
        QCOMPARE(answer.value("count").toDouble(), 4.0);                              // integers are numbers, not strings
        QCOMPARE(answer.value("env").toString(), QString("prod"));
        QCOMPARE(answer.value("tls").toBool(), true);
        QCOMPARE(answer.value("cert").toString(), QString("/etc/cert.pem"));
        QCOMPARE(answer.value("tags").toArray().size(), 2);

        r.server.setJson(reply, QByteArray(), 204);                                   // the user fixes it and retries
        r.interactions->setFieldText("count", "2");
        r.interactions->submit();
        QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->active(), 5000);
        QCOMPARE(QJsonDocument::fromJson(lastBody(r.server, reply)).object().value("answer").toObject().value("count").toDouble(), 2.0);
    }

    void hiddenFieldsAreNotSent()
    {
        Rig r;
        connectRig(r);
        const QString reply = "/api/session/ses_mock/form/frm_1/reply";
        r.server.setJson(reply, QByteArray(), 204);
        r.client->injectEvent("form.created", J(kForm));
        r.interactions->setFieldText("name", "web");
        r.interactions->toggleFieldOption("tags", "b");
        r.interactions->setFieldBool("tls", true);
        r.interactions->setFieldText("cert", "x");
        r.interactions->setFieldBool("tls", false);                                   // hides "cert" again
        r.interactions->submit();
        QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->active(), 5000);
        QVERIFY(!QJsonDocument::fromJson(lastBody(r.server, reply)).object().value("answer").toObject().contains("cert"));
    }

    void cancelFormUsesThePostRouteAndFallsBackToDelete()
    {
        {
            Rig r;
            connectRig(r);
            r.server.setJson("/api/session/ses_mock/form/frm_1/cancel", QByteArray(), 204);
            r.client->injectEvent("form.created", J(kForm));
            r.interactions->reject();                                                  // cancel
            QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->active(), 5000);
            QVERIFY(sent(r.server, "POST", "/api/session/ses_mock/form/frm_1/cancel"));
        }
        {
            Rig r;                                                                     // a build without the /cancel route
            connectRig(r);
            r.server.setJson("/api/session/ses_mock/form/frm_1", QByteArray(), 204);
            r.client->injectEvent("form.created", J(kForm));
            r.interactions->reject();
            QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->active(), 5000);
            QVERIFY(sent(r.server, "POST", "/api/session/ses_mock/form/frm_1/cancel"));
            QVERIFY(sent(r.server, "DELETE", "/api/session/ses_mock/form/frm_1"));
        }
    }

    void urlFormOnlyOffersLinkAndCancel()
    {
        AppConfig config;
        OpenCodeClient client(&config);
        InteractionState s(&client);
        // (no "//" inside a raw string in a Q_OBJECT class: moc would read the rest as a comment and drop the class)
        s.handleEvent("form.created", J("{\"id\":\"frm_u\",\"sessionID\":\"s\",\"title\":\"Sign in\",\"mode\":\"url\",\"url\":\"https:/" "/example.com/auth\"}"));
        QCOMPARE(s.formUrl(), QString("https:/") + QString("/example.com/auth"));
        QVERIFY(s.fields().isEmpty());
        QVERIFY(!s.canSubmit());                                                       // nothing to submit: link or cancel
    }

    // ---- recovery and reconnection -------------------------------------------------------------------------------
    void pendingRequestsAreRecoveredFromTheServerLists()
    {
        Rig r;
        connectRig(r);
        r.server.setJson("/api/session/ses_mock/question",
                         QByteArray(R"({"data":[{"id":"que_9","sessionID":"ses_mock","questions":[{"question":"Go?","header":"Go","options":[{"label":"Yes","description":""}]}]}]})"));
        r.server.setJson("/api/session/ses_mock/form", QByteArray(R"({"data":[)") + QByteArray(kForm) + "]}");
        r.server.setJson("/api/permission/request",
                         QByteArray(R"({"data":[{"id":"per_9","sessionID":"ses_mock","action":"edit"},{"id":"per_z","sessionID":"ses_other","action":"bash"}]})"));
        r.interactions->refresh();
        QTRY_COMPARE_WITH_TIMEOUT(r.interactions->pendingCount(), 3, 5000);            // the other session's one is skipped
        QCOMPARE(r.agent->stateName(), QString("waiting"));                            // sprite and card agree
        r.interactions->refresh();                                                     // asking again adds nothing twice
        QTest::qWait(300);
        QCOMPARE(r.interactions->pendingCount(), 3);
    }

    void aRequestTheServerNoLongerListsIsDropped()
    {
        Rig r;
        connectRig(r);
        r.client->injectEvent("question.asked", J(kQuestion));
        QVERIFY(r.interactions->active());
        QTest::qWait(5);
        r.interactions->refresh();                                                     // server list is {"data":[]}
        QTRY_VERIFY_WITH_TIMEOUT(!r.interactions->active(), 5000);
        QCOMPARE(r.agent->stateName(), QString("thinking"));
    }

    void aMalformedListNeverDropsARequest()
    {
        Rig r;
        connectRig(r);
        r.server.setJson("/api/session/ses_mock/question", QByteArray(R"({"unexpected":true})"));
        r.client->injectEvent("question.asked", J(kQuestion));
        QTest::qWait(5);
        r.interactions->refresh();
        QTest::qWait(400);
        QVERIFY(r.interactions->active());                                             // a wrongly emptied card would hang the agent
    }

    void switchingSessionClearsTheCardAndComingBackRestoresIt()
    {
        Rig r;
        connectRig(r);
        r.server.setJson("/api/session/ses_other", QByteArray(R"({"data":{"id":"ses_other"}})"));
        r.server.setJson("/api/session/ses_other/message", QByteArray(R"({"data":[],"cursor":{"next":null}})"));
        r.server.setJson("/api/session/ses_other/question", QByteArray(R"({"data":[]})"));
        r.server.setJson("/api/session/ses_other/form", QByteArray(R"({"data":[]})"));
        r.client->injectEvent("question.asked", J(kQuestion));
        r.interactions->toggleOption(1);                                               // a draft in progress
        QVERIFY(r.interactions->active());

        r.client->switchSession("ses_other");
        QTRY_COMPARE_WITH_TIMEOUT(r.client->sessionId(), QString("ses_other"), 5000);
        QVERIFY(!r.interactions->active());                                            // that question belongs to the old session
        QCOMPARE(r.agent->stateName(), QString("idle"));

        // the old session is still blocked on the server: switching back finds the question in its pending list
        r.server.setJson("/api/session/ses_mock/question", QByteArray(R"({"data":[)") + QByteArray(kQuestion) + "]}");
        r.client->switchSession("ses_mock");
        QTRY_VERIFY_WITH_TIMEOUT(r.interactions->active(), 5000);
        QCOMPARE(r.interactions->requestId(), QString("que_1"));
        QCOMPARE(r.agent->requestKind(), QString("question"));
    }

    void aStoppedTurnDropsItsPendingRequests()
    {
        Rig r;
        connectRig(r);
        r.client->injectEvent("permission.asked", J(R"({"id":"per_s","sessionID":"ses_mock","action":"bash"})"));
        QVERIFY(r.interactions->active());
        r.client->injectEvent("session.execution.interrupted", J(R"({"sessionID":"ses_mock"})"));
        QVERIFY(!r.interactions->active());
        QCOMPARE(r.agent->stateName(), QString("idle"));
    }

    // ---- sprite state and the conversation ------------------------------------------------------------------------
    void agentStaysWaitingUntilTheLastRequestIsAnswered()
    {
        AgentState a;
        a.setConnected(true);
        a.handleEvent("permission.asked", J(R"({"id":"per_1","action":"bash"})"));
        a.handleEvent("question.asked", J(kQuestion));
        QCOMPARE(a.stateName(), QString("waiting"));
        QCOMPARE(a.permissionId(), QString("per_1"));
        a.handleEvent("permission.replied", J(R"({"id":"per_1"})"));
        QCOMPARE(a.stateName(), QString("waiting"));                                   // the question is still open
        QCOMPARE(a.requestKind(), QString("question"));
        QCOMPARE(a.permissionId(), QString("que_1"));
        a.handleEvent("question.replied", J(R"({"id":"que_1"})"));
        QCOMPARE(a.stateName(), QString("thinking"));
    }

    void conversationRecordsTheQuestionAndWhatWasAnswered()
    {
        ConversationModel m;
        m.applyEvent("question.asked", J(kQuestion));
        QCOMPARE(m.rowCount(), 1);
        const auto idx = m.index(0);
        QCOMPARE(m.data(idx, ConversationModel::RequestKindRole).toString(), QString("question"));
        QVERIFY(m.data(idx, ConversationModel::TextRole).toString().contains("Which database?"));
        QCOMPARE(m.data(idx, ConversationModel::StatusRole).toString(), QString("pending"));
        m.applyEvent("question.replied", J(R"({"id":"que_1","answers":[["MySQL"],["Seeds","Fixtures"]]})"));
        QCOMPARE(m.data(idx, ConversationModel::StatusRole).toString(), QString("answered"));
        QCOMPARE(m.data(idx, ConversationModel::DetailRole).toString(), QString("MySQL; Seeds, Fixtures"));
        QCOMPARE(m.rowCount(), 1);
    }
};

QTEST_GUILESS_MAIN(TstInteraction)
#include "tst_interaction.moc"
