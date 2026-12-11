#pragma once
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

class OpenCodeClient;

// Everything opencode can ask the user in the middle of a turn, answered inside the overlay:
//   permission  - allow once / always / reject a tool action          (V1 + V2 events, V2 reply route)
//   question    - the question tool: 1..n questions, each single or multiple choice, optionally a typed answer
//   form        - V2 forms: typed fields (string, number, integer, boolean, multiselect), `when` conditions, or a URL
//
// The class owns the QUEUE of pending requests (oldest first; the oldest is the one on screen) and the user's DRAFT
// answer for each of them, so navigating between questions, or switching the session and coming back, loses nothing.
// QML only draws `kind`, `permission`, `question`, `fields` ... and calls the slots; it never builds JSON.
//
// Sources of truth: (1) bus events handed in through the OpenCodeClient::serverEvent signal, (2) the server's
// pending lists (GET /api/session/{sid}/question|form, GET /api/permission/request), read on connect, on session
// change and after a turn ends. The SSE stream is documented as volatile, so a request announced while the stream
// was down is recovered from the list, and a request answered elsewhere disappears from it.
class InteractionState : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(QString kind READ kind NOTIFY changed)                 // permission | question | form | ""
    Q_PROPERTY(QString requestId READ requestId NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY changed)     // including the one on screen
    Q_PROPERTY(bool busy READ busy NOTIFY changed)                    // an answer is on its way
    Q_PROPERTY(QString error READ error NOTIFY changed)               // why the last answer was not accepted
    Q_PROPERTY(bool fromSubagent READ fromSubagent NOTIFY changed)    // asked by a sub-agent's child session
    Q_PROPERTY(QVariantMap permission READ permission NOTIFY changed)
    Q_PROPERTY(int questionIndex READ questionIndex NOTIFY changed)
    Q_PROPERTY(int questionCount READ questionCount NOTIFY changed)
    Q_PROPERTY(QVariantMap question READ question NOTIFY changed)
    Q_PROPERTY(QVariantList questionStates READ questionStates NOTIFY changed)   // answered? per question
    Q_PROPERTY(QVariantList fields READ fields NOTIFY changed)        // visible form fields
    Q_PROPERTY(QString formUrl READ formUrl NOTIFY changed)           // form mode "url"
    Q_PROPERTY(bool canSubmit READ canSubmit NOTIFY changed)
public:
    explicit InteractionState(OpenCodeClient *client, QObject *parent = nullptr);

    bool active() const { return !m_queue.isEmpty(); }
    QString kind() const;
    QString requestId() const;
    QString title() const;
    int pendingCount() const { return int(m_queue.size()); }
    bool busy() const;
    QString error() const;
    bool fromSubagent() const;
    QVariantMap permission() const;
    int questionIndex() const;
    int questionCount() const;
    QVariantMap question() const;
    QVariantList questionStates() const;
    QVariantList fields() const;
    QString formUrl() const;
    bool canSubmit() const;

    // ---- events in (public so tests can feed them without a network) ----------------------------------------------
    void handleEvent(const QString &type, const QJsonObject &properties);
    // Server pending lists (path as passed to OpenCodeClient::fetchJson).
    void handleList(const QString &path, const QJsonDocument &document, int status);
    // Ask the server which requests are pending for our session (and sub-agent sessions). V2 only.
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void clear();

    // ---- permission ------------------------------------------------------------------------------------------------
    Q_INVOKABLE void allowOnce();
    Q_INVOKABLE void allowAlways();
    Q_INVOKABLE void reject();               // permission: reject. question: reject. form: cancel.

    // ---- question --------------------------------------------------------------------------------------------------
    Q_INVOKABLE void toggleOption(int optionIndex);          // current question; single choice replaces the pick
    Q_INVOKABLE void setCustomText(const QString &text);     // current question's typed answer
    Q_INVOKABLE void goTo(int questionIndex);
    Q_INVOKABLE void next();
    Q_INVOKABLE void back();

    // ---- form ------------------------------------------------------------------------------------------------------
    Q_INVOKABLE void setFieldText(const QString &key, const QString &text);        // string/number/integer input
    Q_INVOKABLE void setFieldBool(const QString &key, bool value);
    Q_INVOKABLE void selectFieldOption(const QString &key, const QString &value);  // string field with options
    Q_INVOKABLE void toggleFieldOption(const QString &key, const QString &value);  // multiselect
    Q_INVOKABLE void setFieldCustom(const QString &key, const QString &text);      // "other" text of a select field
    Q_INVOKABLE void openFormUrl();

    // question: send the answers. form: send the values. Both validate first and say what is missing.
    Q_INVOKABLE void submit();

    // ---- pure helpers (unit-tested) --------------------------------------------------------------------------------
    // Validates one form field value; returns "" when fine. spec = the Form.Field object from the server.
    static QString validateField(const QJsonObject &spec, const QVariant &value, const QString &customText);
    // Whether every `when` condition of a field holds for the current values.
    static bool whenHolds(const QJsonArray &when, const QVariantMap &values);

signals:
    void changed();

private:
    struct Option { QString label; QString description; };
    struct Question {
        QString header, text;
        bool multiple = false;
        bool custom = true;                  // a typed answer is allowed (opencode default)
        QList<Option> options;
        QSet<int> chosen;
        QString customText;
    };
    struct Pending {
        QString kind, id, sessionId;
        QString title, message, url, source;
        QStringList resources;
        QVariantList details;                // [{key, value}] from permission metadata
        QList<Question> questions;
        int index = 0;
        QList<QJsonObject> fieldSpecs;       // forms
        QVariantMap values;                  // forms: key -> value (text for inputs, bool, QStringList)
        QVariantMap customTexts;             // forms: key -> typed "other" text of select fields
        bool showErrors = false;             // form validation messages appear after the first submit attempt
        bool busy = false;
        QString error;
        qint64 seenMs = 0;
    };

    Pending *find(const QString &id);
    Pending *current() { return m_queue.isEmpty() ? nullptr : &m_queue.first(); }
    const Pending *current() const { return m_queue.isEmpty() ? nullptr : &m_queue.first(); }
    void addPermission(const QJsonObject &p);
    void addQuestion(const QJsonObject &p);
    void addForm(const QJsonObject &p);
    void remove(const QString &id);
    void removeForSession(const QString &sessionId);
    void onResult(const QString &id, const QString &kind, bool ok, bool settled, const QString &message);
    void sendDecision(const QString &decision);
    bool questionAnswered(const Question &q) const;
    QJsonArray questionAnswers(const Pending &p) const;
    QJsonObject formAnswer(const Pending &p, QString *firstError) const;
    bool fieldVisible(const Pending &p, const QJsonObject &spec) const;
    QVariantMap fieldView(const Pending &p, const QJsonObject &spec) const;
    void markDirty(Pending *p);

    OpenCodeClient *m_client;
    QList<Pending> m_queue;
    QHash<QString, qint64> m_fetchStarted;   // "kind|session" -> when the list request left
};
