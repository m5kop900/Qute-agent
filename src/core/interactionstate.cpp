#include "interactionstate.h"

#include "opencodeclient.h"

#include <QDate>
#include <QDateTime>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace {

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

QString idOf(const QJsonObject &p)
{
    QString id = p.value("id").toString();
    if (id.isEmpty()) id = p.value("requestID").toString();
    if (id.isEmpty()) id = p.value("formID").toString();
    return id;
}

QString sessionOf(const QJsonObject &p)
{
    return p.value("sessionID").toString();
}

// A JSON value as one readable line (permission metadata can hold anything).
QString flat(const QJsonValue &v)
{
    switch (v.type()) {
    case QJsonValue::String: return v.toString();
    case QJsonValue::Double: return QString::number(v.toDouble(), 'g', 12);
    case QJsonValue::Bool:   return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    case QJsonValue::Array: {
        QStringList parts;
        for (const QJsonValue &e : v.toArray()) parts << flat(e);
        return parts.join(QStringLiteral(", "));
    }
    case QJsonValue::Object: return QString::fromUtf8(QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact));
    default: return QString();
    }
}

QString clip(const QString &s, int n = 400)
{
    return s.size() <= n ? s : s.left(n) + QStringLiteral("…");
}

bool numberOf(const QJsonValue &v, double *out)
{
    if (v.isDouble()) { *out = v.toDouble(); return true; }
    return false;                                 // the schema also allows "NaN"/"Infinity" strings: not a bound
}

} // namespace

InteractionState::InteractionState(OpenCodeClient *client, QObject *parent)
    : QObject(parent), m_client(client)
{
    if (!m_client)
        return;
    connect(m_client, &OpenCodeClient::serverEvent, this, &InteractionState::handleEvent);
    connect(m_client, &OpenCodeClient::jsonFetched, this, &InteractionState::handleList);
    connect(m_client, &OpenCodeClient::interactionResult, this, &InteractionState::onResult);
    connect(m_client, &OpenCodeClient::sessionChanged, this, [this] {
        clear();                                  // the pending requests belong to the session we just left
        refresh();                                // ... and the session we arrived in may have some of its own
    });
    connect(m_client, &OpenCodeClient::connectedChanged, this, [this](bool up) {
        if (up) refresh();
    });
}

// ---- views ---------------------------------------------------------------------------------------------------------
QString InteractionState::kind() const { const Pending *p = current(); return p ? p->kind : QString(); }
QString InteractionState::requestId() const { const Pending *p = current(); return p ? p->id : QString(); }
bool InteractionState::busy() const { const Pending *p = current(); return p && p->busy; }
QString InteractionState::error() const { const Pending *p = current(); return p ? p->error : QString(); }

bool InteractionState::fromSubagent() const
{
    const Pending *p = current();
    return p && m_client && !p->sessionId.isEmpty() && !m_client->sessionId().isEmpty()
           && p->sessionId != m_client->sessionId();
}

QString InteractionState::title() const
{
    const Pending *p = current();
    if (!p) return {};
    if (p->kind == QLatin1String("question")) {
        const Question &q = p->questions.value(p->index);
        return q.header.isEmpty() ? tr("Question") : q.header;
    }
    return p->title;
}

QVariantMap InteractionState::permission() const
{
    const Pending *p = current();
    if (!p || p->kind != QLatin1String("permission"))
        return {};
    return {{"action", p->title}, {"message", p->message}, {"resources", p->resources}, {"details", p->details},
            {"source", p->source}};
}

int InteractionState::questionIndex() const { const Pending *p = current(); return p ? p->index : 0; }
int InteractionState::questionCount() const { const Pending *p = current(); return p ? int(p->questions.size()) : 0; }

QVariantMap InteractionState::question() const
{
    const Pending *p = current();
    if (!p || p->kind != QLatin1String("question") || p->questions.isEmpty())
        return {};
    const Question &q = p->questions.at(p->index);
    QVariantList opts;
    for (int i = 0; i < q.options.size(); ++i)
        opts << QVariantMap{{"label", q.options.at(i).label}, {"description", q.options.at(i).description},
                            {"selected", q.chosen.contains(i)}};
    return {{"header", q.header}, {"text", q.text}, {"multiple", q.multiple}, {"custom", q.custom},
            {"options", opts}, {"customText", q.customText}, {"answered", questionAnswered(q)}};
}

QVariantList InteractionState::questionStates() const
{
    QVariantList out;
    if (const Pending *p = current(); p && p->kind == QLatin1String("question"))
        for (const Question &q : p->questions)
            out << questionAnswered(q);
    return out;
}

QString InteractionState::formUrl() const { const Pending *p = current(); return p ? p->url : QString(); }

bool InteractionState::fieldVisible(const Pending &p, const QJsonObject &spec) const
{
    return whenHolds(spec.value("when").toArray(), p.values);
}

QVariantList InteractionState::fields() const
{
    QVariantList out;
    const Pending *p = current();
    if (!p || p->kind != QLatin1String("form"))
        return out;
    for (const QJsonObject &spec : p->fieldSpecs)
        if (fieldVisible(*p, spec))
            out << fieldView(*p, spec);
    return out;
}

QVariantMap InteractionState::fieldView(const Pending &p, const QJsonObject &spec) const
{
    const QString key = spec.value("key").toString();
    const QString type = spec.value("type").toString();
    const QJsonArray options = spec.value("options").toArray();
    const QVariant value = p.values.value(key);
    const QString custom = p.customTexts.value(key).toString();

    QVariantList opts;
    const QStringList selected = value.toStringList();
    for (const QJsonValue &ov : options) {
        const QJsonObject o = ov.toObject();
        const QString v = o.value("value").toString();
        const bool on = type == QLatin1String("multiselect") ? selected.contains(v)
                                                              : (custom.isEmpty() && value.toString() == v);
        opts << QVariantMap{{"value", v}, {"label", o.value("label").toString(v)},
                            {"description", o.value("description").toString()}, {"selected", on}};
    }
    QString input = QStringLiteral("text");
    if (type == QLatin1String("boolean")) input = QStringLiteral("boolean");
    else if (type == QLatin1String("multiselect")) input = QStringLiteral("multiselect");
    else if (type == QLatin1String("number") || type == QLatin1String("integer")) input = type;
    else if (!options.isEmpty()) input = QStringLiteral("select");

    const QString err = p.showErrors ? validateField(spec, value, custom) : QString();
    return {{"key", key},
            {"title", spec.value("title").toString(key)},
            {"description", spec.value("description").toString()},
            {"input", input},
            {"required", spec.value("required").toBool()},
            {"options", opts},
            {"custom", spec.value("custom").toBool()},
            {"customText", custom},
            {"text", value.metaType().id() == QMetaType::QString ? value.toString() : QString()},
            {"checked", value.toBool()},
            {"placeholder", spec.value("placeholder").toString()},
            {"format", spec.value("format").toString()},
            {"error", err}};
}

bool InteractionState::questionAnswered(const Question &q) const
{
    return !q.chosen.isEmpty() || !q.customText.trimmed().isEmpty();
}

bool InteractionState::canSubmit() const
{
    const Pending *p = current();
    if (!p || p->busy)
        return false;
    if (p->kind == QLatin1String("question")) {
        for (const Question &q : p->questions)
            if (!questionAnswered(q)) return false;
        return !p->questions.isEmpty();
    }
    if (p->kind == QLatin1String("form"))
        return p->url.isEmpty();                  // validation messages explain what is missing
    return false;
}

// ---- queue ---------------------------------------------------------------------------------------------------------
InteractionState::Pending *InteractionState::find(const QString &id)
{
    for (Pending &p : m_queue)
        if (p.id == id) return &p;
    return nullptr;
}

void InteractionState::markDirty(Pending *p)
{
    Q_UNUSED(p)
    emit changed();
}

void InteractionState::clear()
{
    if (m_queue.isEmpty())
        return;
    m_queue.clear();
    emit changed();
}

void InteractionState::remove(const QString &id)
{
    for (int i = 0; i < m_queue.size(); ++i) {
        if (m_queue.at(i).id == id) {
            m_queue.removeAt(i);
            emit changed();
            return;
        }
    }
}

void InteractionState::removeForSession(const QString &sessionId)
{
    bool any = false;
    for (int i = int(m_queue.size()) - 1; i >= 0; --i) {
        if (sessionId.isEmpty() || m_queue.at(i).sessionId == sessionId) {
            m_queue.removeAt(i);
            any = true;
        }
    }
    if (any)
        emit changed();
}

void InteractionState::addPermission(const QJsonObject &p)
{
    const QString id = idOf(p);
    if (id.isEmpty())
        return;
    Pending n;
    n.kind = QStringLiteral("permission");
    n.id = id;
    n.sessionId = sessionOf(p);
    // V2 Permission.Request {id, sessionID, action, resources[], save?, metadata?, source?{type,messageID,callID}, message?}
    // V1 {id, type, pattern, title, metadata, sessionID}
    n.title = p.value("action").toString();
    if (n.title.isEmpty()) n.title = p.value("permission").toString();
    if (n.title.isEmpty()) n.title = p.value("type").toString();
    n.message = p.value("message").toString();
    if (n.message.isEmpty()) n.message = p.value("title").toString();
    for (const QJsonValue &v : p.value("resources").toArray()) n.resources << v.toString();
    if (n.resources.isEmpty())
        for (const QJsonValue &v : p.value("patterns").toArray()) n.resources << v.toString();
    if (n.resources.isEmpty()) {
        const QJsonValue pat = p.value("pattern");
        if (pat.isArray()) { for (const QJsonValue &v : pat.toArray()) n.resources << v.toString(); }
        else if (pat.isString()) n.resources << pat.toString();
    }
    const QJsonObject meta = p.value("metadata").toObject();
    for (auto it = meta.constBegin(); it != meta.constEnd(); ++it) {
        const QString text = clip(flat(it.value()));
        if (!text.isEmpty())
            n.details << QVariantMap{{"key", it.key()}, {"value", text}};
    }
    const QJsonObject src = p.value("source").toObject();
    if (!src.isEmpty())
        n.source = src.value("type").toString() + (src.contains("callID") ? QStringLiteral(" ") + src.value("callID").toString() : QString());
    n.seenMs = nowMs();

    if (Pending *old = find(id)) {                // announced again (permission.updated): refresh the text only
        n.seenMs = old->seenMs;
        n.busy = old->busy;
        *old = n;
        emit changed();
        return;
    }
    m_queue.append(n);
    emit changed();
}

void InteractionState::addQuestion(const QJsonObject &p)
{
    const QString id = idOf(p);
    if (id.isEmpty() || find(id))
        return;
    Pending n;
    n.kind = QStringLiteral("question");
    n.id = id;
    n.sessionId = sessionOf(p);
    for (const QJsonValue &qv : p.value("questions").toArray()) {
        const QJsonObject q = qv.toObject();
        Question item;
        item.header = q.value("header").toString();
        item.text = q.value("question").toString();
        item.multiple = q.value("multiple").toBool(false);
        item.custom = q.value("custom").toBool(true);       // opencode lets the user type an answer unless told not to
        for (const QJsonValue &ov : q.value("options").toArray()) {
            const QJsonObject o = ov.toObject();
            item.options.append({o.value("label").toString(), o.value("description").toString()});
        }
        n.questions.append(item);
    }
    if (n.questions.isEmpty())
        return;                                             // nothing to ask
    n.seenMs = nowMs();
    m_queue.append(n);
    emit changed();
}

void InteractionState::addForm(const QJsonObject &p)
{
    const QString id = idOf(p);
    if (id.isEmpty() || find(id))
        return;
    Pending n;
    n.kind = QStringLiteral("form");
    n.id = id;
    n.sessionId = sessionOf(p);
    n.title = p.value("title").toString();
    if (n.title.isEmpty()) n.title = tr("opencode asks a question");
    if (p.value("mode").toString() == QLatin1String("url")) {
        n.url = p.value("url").toString();
        if (n.url.isEmpty()) return;
    } else {
        for (const QJsonValue &fv : p.value("fields").toArray()) {
            const QJsonObject f = fv.toObject();
            const QString key = f.value("key").toString();
            if (key.isEmpty()) continue;
            n.fieldSpecs.append(f);
            const QString type = f.value("type").toString();
            const QJsonValue def = f.value("default");
            if (type == QLatin1String("boolean"))
                n.values.insert(key, def.toBool(false));
            else if (type == QLatin1String("multiselect")) {
                QStringList d;
                for (const QJsonValue &v : def.toArray()) d << v.toString();
                n.values.insert(key, d);
            } else if (type == QLatin1String("number") || type == QLatin1String("integer")) {
                double d;
                n.values.insert(key, numberOf(def, &d) ? QString::number(d, 'g', 15) : QString());
            } else {
                n.values.insert(key, def.toString());
            }
        }
        if (n.fieldSpecs.isEmpty())
            return;
    }
    n.seenMs = nowMs();
    m_queue.append(n);
    emit changed();
}

// ---- events in -----------------------------------------------------------------------------------------------------
void InteractionState::handleEvent(const QString &type, const QJsonObject &p)
{
    if (type == QLatin1String("permission.asked") || type == QLatin1String("permission.updated"))
        addPermission(p);
    else if (type == QLatin1String("question.asked"))
        addQuestion(p);
    else if (type == QLatin1String("form.created"))
        addForm(p);
    else if (type == QLatin1String("permission.replied") || type == QLatin1String("question.replied")
             || type == QLatin1String("question.rejected") || type == QLatin1String("form.replied")
             || type == QLatin1String("form.cancelled"))
        remove(idOf(p));
    else if (type == QLatin1String("session.execution.interrupted") || type == QLatin1String("session.execution.failed"))
        removeForSession(sessionOf(p));               // the server drops what a stopped/failed turn was waiting for
    else if (type == QLatin1String("server.connected") || type == QLatin1String("session.idle"))
        refresh();
}

void InteractionState::refresh()
{
    if (!m_client || !m_client->supportsForms() || m_client->sessionId().isEmpty())
        return;
    for (const QString &sid : m_client->interactionSessions()) {
        for (const char *kind : {"question", "form"}) {
            m_fetchStarted.insert(QStringLiteral("%1|%2").arg(QLatin1String(kind), sid), nowMs());
            m_client->fetchJson(QStringLiteral("/api/session/%1/%2").arg(sid, QLatin1String(kind)));
        }
    }
    m_fetchStarted.insert(QStringLiteral("permission|*"), nowMs());
    m_client->fetchJson(QStringLiteral("/api/permission/request"));
}

void InteractionState::handleList(const QString &path, const QJsonDocument &document, int status)
{
    if (status < 200 || status >= 300 || !m_client)
        return;
    static const QRegularExpression re(QStringLiteral("^/api/session/([^/?]+)/(question|form)$"));
    QString kind, sid;
    const QString bare = path.left(path.indexOf(QLatin1Char('?')));
    if (const auto m = re.match(bare); m.hasMatch()) {
        sid = m.captured(1);
        kind = m.captured(2);
    } else if (bare == QLatin1String("/api/permission/request")) {
        kind = QStringLiteral("permission");
        sid = QStringLiteral("*");
    } else {
        return;
    }
    const QStringList ours = m_client->interactionSessions();
    if (sid != QLatin1String("*") && !ours.contains(sid))
        return;                                       // an answer for a session we have since left

    const qint64 started = m_fetchStarted.value(QStringLiteral("%1|%2").arg(kind, sid), 0);
    QSet<QString> listed;
    for (const QJsonValue &v : OpenCodeClient::extractArray(document)) {
        QJsonObject o = v.toObject();
        const QString osid = sessionOf(o);
        if (kind == QLatin1String("permission") && !ours.contains(osid))
            continue;                                 // another session's permission (the list is project-wide)
        if (osid.isEmpty())
            o.insert("sessionID", sid == QLatin1String("*") ? m_client->sessionId() : sid);
        listed.insert(idOf(o));
        if (!find(idOf(o)))                           // adopted through the client so the sprite and the
            m_client->injectEvent(kind == QLatin1String("permission") ? QStringLiteral("permission.asked")
                                  : kind == QLatin1String("question") ? QStringLiteral("question.asked")
                                                                      : QStringLiteral("form.created"), o);
    }
    // Requests the server no longer lists were answered or cancelled elsewhere: drop them, unless they arrived after
    // this list was requested (then the list simply predates them).
    // Only a well-formed {data:[...]} answer for question/form lists may remove anything: a wrongly emptied card would
    // leave the agent waiting for an answer nobody can give (a stale card heals itself: replying gets 404/409 and
    // is dropped as settled). The project-wide permission list is only used to ADOPT requests, never to drop them
    // (upstream: it is empty after a server restart although the session still waits).
    const bool wellFormed = document.isObject() && document.object().value("data").isArray();
    QStringList gone;
    if (wellFormed && kind != QLatin1String("permission"))
        for (const Pending &p : std::as_const(m_queue))
            if (p.kind == kind && p.sessionId == sid && !listed.contains(p.id) && p.seenMs <= started && !p.busy)
                gone << p.id;
    for (const QString &id : gone) {
        remove(id);
        m_client->injectEvent(kind == QLatin1String("permission") ? QStringLiteral("permission.replied")
                              : kind == QLatin1String("question") ? QStringLiteral("question.rejected")
                                                                  : QStringLiteral("form.cancelled"),
                              QJsonObject{{"id", id}, {"sessionID", m_client->sessionId()}, {"settled", true}});
    }
}

void InteractionState::onResult(const QString &id, const QString &kind, bool ok, bool settled, const QString &message)
{
    Q_UNUSED(kind)
    Pending *p = find(id);
    if (!p)
        return;
    p->busy = false;
    if (!ok && !settled)
        p->error = message.isEmpty() ? tr("opencode did not accept the answer.") : message;
    else
        p->error.clear();
    emit changed();                                   // an accepted answer is removed by its replied/cancelled event
}

// ---- permission ----------------------------------------------------------------------------------------------------
void InteractionState::sendDecision(const QString &decision)
{
    Pending *p = current();
    if (!p || p->kind != QLatin1String("permission") || p->busy || !m_client)
        return;
    p->busy = true;
    p->error.clear();
    emit changed();
    m_client->replyPermission(p->sessionId.isEmpty() ? m_client->sessionId() : p->sessionId, p->id, decision);
}

void InteractionState::allowOnce() { sendDecision(QStringLiteral("once")); }
void InteractionState::allowAlways() { sendDecision(QStringLiteral("always")); }

void InteractionState::reject()
{
    Pending *p = current();
    if (!p || p->busy || !m_client)
        return;
    const QString sid = p->sessionId.isEmpty() ? m_client->sessionId() : p->sessionId;
    if (p->kind == QLatin1String("permission")) {
        sendDecision(QStringLiteral("reject"));
        return;
    }
    p->busy = true;
    p->error.clear();
    emit changed();
    if (p->kind == QLatin1String("question"))
        m_client->rejectQuestion(sid, p->id);
    else
        m_client->cancelForm(sid, p->id);
}

// ---- question ------------------------------------------------------------------------------------------------------
void InteractionState::toggleOption(int optionIndex)
{
    Pending *p = current();
    if (!p || p->kind != QLatin1String("question") || p->busy)
        return;
    Question &q = p->questions[p->index];
    if (optionIndex < 0 || optionIndex >= q.options.size())
        return;
    if (q.multiple) {
        if (q.chosen.contains(optionIndex)) q.chosen.remove(optionIndex);
        else q.chosen.insert(optionIndex);
    } else {
        const bool was = q.chosen.contains(optionIndex);
        q.chosen.clear();
        if (!was) q.chosen.insert(optionIndex);
        if (!q.chosen.isEmpty())
            q.customText.clear();                     // one answer: picking an option replaces a typed one
    }
    p->error.clear();
    emit changed();
}

void InteractionState::setCustomText(const QString &text)
{
    Pending *p = current();
    if (!p || p->kind != QLatin1String("question") || p->busy)
        return;
    Question &q = p->questions[p->index];
    if (!q.custom || q.customText == text)
        return;
    q.customText = text;
    if (!q.multiple && !text.trimmed().isEmpty())
        q.chosen.clear();                             // one answer: typing replaces the picked option
    p->error.clear();
    emit changed();
}

void InteractionState::goTo(int i)
{
    Pending *p = current();
    if (!p || p->kind != QLatin1String("question") || i < 0 || i >= p->questions.size() || i == p->index)
        return;
    p->index = i;
    emit changed();
}

void InteractionState::next() { if (const Pending *p = current()) goTo(p->index + 1); }
void InteractionState::back() { if (const Pending *p = current()) goTo(p->index - 1); }

QJsonArray InteractionState::questionAnswers(const Pending &p) const
{
    // One entry per question, in order; each entry lists the labels picked (option order) and the typed answer.
    QJsonArray out;
    for (const Question &q : p.questions) {
        QJsonArray picks;
        QList<int> idx = q.chosen.values();
        std::sort(idx.begin(), idx.end());
        for (int i : idx) picks.append(q.options.at(i).label);
        const QString typed = q.customText.trimmed();
        if (q.custom && !typed.isEmpty()) picks.append(typed);
        out.append(picks);
    }
    return out;
}

// ---- form ----------------------------------------------------------------------------------------------------------
bool InteractionState::whenHolds(const QJsonArray &when, const QVariantMap &values)
{
    for (const QJsonValue &cv : when) {
        const QJsonObject c = cv.toObject();
        const QString key = c.value("key").toString();
        const QJsonValue want = c.value("value");
        const QVariant have = values.value(key);
        bool equal;
        if (want.isBool())
            equal = values.contains(key) && have.toBool() == want.toBool();
        else if (want.isDouble())
            equal = values.contains(key) && have.toString().toDouble() == want.toDouble();
        else if (have.metaType().id() == QMetaType::QStringList)
            equal = have.toStringList().contains(want.toString());
        else
            equal = values.contains(key) && have.toString() == want.toString();
        const bool op = c.value("op").toString() == QLatin1String("neq") ? !equal : equal;
        if (!op)
            return false;
    }
    return true;
}

QString InteractionState::validateField(const QJsonObject &spec, const QVariant &value, const QString &customText)
{
    const QString type = spec.value("type").toString();
    const bool required = spec.value("required").toBool();
    const QString label = spec.value("title").toString(spec.value("key").toString());

    if (type == QLatin1String("boolean"))
        return {};
    if (type == QLatin1String("multiselect")) {
        QStringList picked = value.toStringList();
        if (!customText.trimmed().isEmpty() && spec.value("custom").toBool())
            picked << customText.trimmed();
        const int n = int(picked.size());
        const int minItems = spec.value("minItems").toInt(required ? 1 : 0);
        if (n < minItems) return tr("%1: choose at least %2").arg(label).arg(minItems);
        if (spec.contains("maxItems") && n > spec.value("maxItems").toInt()) return tr("%1: choose at most %2").arg(label).arg(spec.value("maxItems").toInt());
        return {};
    }

    QString text = value.toString();
    if (!customText.trimmed().isEmpty() && spec.value("custom").toBool())
        text = customText.trimmed();
    if (text.trimmed().isEmpty())
        return required ? tr("%1 is required").arg(label) : QString();

    if (type == QLatin1String("number") || type == QLatin1String("integer")) {
        bool ok = false;
        const double d = text.trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(d)) return tr("%1 must be a number").arg(label);
        if (type == QLatin1String("integer") && d != std::floor(d)) return tr("%1 must be a whole number").arg(label);
        double bound;
        if (numberOf(spec.value("minimum"), &bound) && d < bound) return tr("%1 must be at least %2").arg(label).arg(bound);
        if (numberOf(spec.value("maximum"), &bound) && d > bound) return tr("%1 must be at most %2").arg(label).arg(bound);
        return {};
    }

    // string
    const QJsonArray options = spec.value("options").toArray();
    if (!options.isEmpty() && customText.trimmed().isEmpty()) {
        bool known = false;
        for (const QJsonValue &o : options)
            if (o.toObject().value("value").toString() == text) known = true;
        if (!known) return tr("%1: choose one of the options").arg(label);
    }
    if (spec.contains("minLength") && text.size() < spec.value("minLength").toInt())
        return tr("%1 must be at least %2 characters").arg(label).arg(spec.value("minLength").toInt());
    if (spec.contains("maxLength") && text.size() > spec.value("maxLength").toInt())
        return tr("%1 must be at most %2 characters").arg(label).arg(spec.value("maxLength").toInt());
    const QString pattern = spec.value("pattern").toString();
    if (!pattern.isEmpty()) {
        const QRegularExpression re(pattern);
        if (re.isValid() && !re.match(text).hasMatch())
            return tr("%1 does not match the expected format").arg(label);
    }
    const QString format = spec.value("format").toString();
    if (format == QLatin1String("email")) {
        static const QRegularExpression email(QStringLiteral("^[^@\\s]+@[^@\\s]+\\.[^@\\s]+$"));
        if (!email.match(text).hasMatch()) return tr("%1 must be an email address").arg(label);
    } else if (format == QLatin1String("uri")) {
        const QUrl u(text, QUrl::StrictMode);
        if (!u.isValid() || u.scheme().isEmpty()) return tr("%1 must be a URL").arg(label);
    } else if (format == QLatin1String("date")) {
        if (!QDate::fromString(text, Qt::ISODate).isValid()) return tr("%1 must be a date (YYYY-MM-DD)").arg(label);
    } else if (format == QLatin1String("date-time")) {
        if (!QDateTime::fromString(text, Qt::ISODate).isValid()) return tr("%1 must be a date and time (ISO 8601)").arg(label);
    }
    return {};
}

QJsonObject InteractionState::formAnswer(const Pending &p, QString *firstError) const
{
    QJsonObject out;
    for (const QJsonObject &spec : p.fieldSpecs) {
        if (!fieldVisible(p, spec))
            continue;                                 // a field hidden by its `when` is not part of the answer
        const QString key = spec.value("key").toString();
        const QString type = spec.value("type").toString();
        const QVariant v = p.values.value(key);
        const QString custom = p.customTexts.value(key).toString().trimmed();
        const QString err = validateField(spec, v, custom);
        if (!err.isEmpty() && firstError && firstError->isEmpty())
            *firstError = err;

        if (type == QLatin1String("boolean")) {
            out.insert(key, v.toBool());
        } else if (type == QLatin1String("multiselect")) {
            QJsonArray a;
            // keep the option order of the form, then the typed extra
            for (const QJsonValue &o : spec.value("options").toArray()) {
                const QString ov = o.toObject().value("value").toString();
                if (v.toStringList().contains(ov)) a.append(ov);
            }
            if (!custom.isEmpty() && spec.value("custom").toBool()) a.append(custom);
            if (!a.isEmpty() || spec.value("required").toBool())
                out.insert(key, a);
        } else if (type == QLatin1String("number") || type == QLatin1String("integer")) {
            const QString t = v.toString().trimmed();
            if (t.isEmpty()) continue;
            const double d = t.toDouble();
            if (type == QLatin1String("integer")) out.insert(key, double(qint64(d)));
            else out.insert(key, d);
        } else {
            const QString t = (!custom.isEmpty() && spec.value("custom").toBool()) ? custom : v.toString();
            if (!t.trimmed().isEmpty() || spec.value("required").toBool())
                out.insert(key, t);
        }
    }
    return out;
}

void InteractionState::setFieldText(const QString &key, const QString &text)
{
    Pending *p = current();
    if (!p || p->kind != QLatin1String("form") || p->busy || p->values.value(key).toString() == text)
        return;
    p->values.insert(key, text);
    p->error.clear();
    emit changed();
}

void InteractionState::setFieldBool(const QString &key, bool value)
{
    Pending *p = current();
    if (!p || p->kind != QLatin1String("form") || p->busy)
        return;
    p->values.insert(key, value);                     // may reveal or hide fields through their `when`
    p->error.clear();
    emit changed();
}

void InteractionState::selectFieldOption(const QString &key, const QString &value)
{
    Pending *p = current();
    if (!p || p->kind != QLatin1String("form") || p->busy)
        return;
    p->values.insert(key, value);
    p->customTexts.remove(key);                       // a field has one answer: the pick replaces the typed text
    p->error.clear();
    emit changed();
}

void InteractionState::toggleFieldOption(const QString &key, const QString &value)
{
    Pending *p = current();
    if (!p || p->kind != QLatin1String("form") || p->busy)
        return;
    QStringList cur = p->values.value(key).toStringList();
    if (cur.contains(value)) cur.removeAll(value);
    else cur << value;
    p->values.insert(key, cur);
    p->error.clear();
    emit changed();
}

void InteractionState::setFieldCustom(const QString &key, const QString &text)
{
    Pending *p = current();
    if (!p || p->kind != QLatin1String("form") || p->busy || p->customTexts.value(key).toString() == text)
        return;
    p->customTexts.insert(key, text);
    // For a single-value field typing replaces a picked option; a multiselect keeps its picks and adds the text.
    for (const QJsonObject &spec : p->fieldSpecs)
        if (spec.value("key").toString() == key && spec.value("type").toString() != QLatin1String("multiselect")
            && !text.trimmed().isEmpty())
            p->values.insert(key, QString());
    p->error.clear();
    emit changed();
}

void InteractionState::openFormUrl()
{
    const Pending *p = current();
    if (p && !p->url.isEmpty())
        QDesktopServices::openUrl(QUrl(p->url));      // only on the user's click: the card never opens a browser itself
}

void InteractionState::submit()
{
    Pending *p = current();
    if (!p || p->busy || !m_client)
        return;
    const QString sid = p->sessionId.isEmpty() ? m_client->sessionId() : p->sessionId;
    if (p->kind == QLatin1String("question")) {
        for (int i = 0; i < p->questions.size(); ++i) {
            if (!questionAnswered(p->questions.at(i))) {
                p->index = i;                         // show the question that still needs an answer
                p->error = tr("Answer every question first.");
                emit changed();
                return;
            }
        }
        p->busy = true;
        p->error.clear();
        emit changed();
        m_client->answerQuestion(sid, p->id, questionAnswers(*p));
    } else if (p->kind == QLatin1String("form") && p->url.isEmpty()) {
        QString firstError;
        const QJsonObject answer = formAnswer(*p, &firstError);
        p->showErrors = true;
        if (!firstError.isEmpty()) {
            p->error = firstError;
            emit changed();
            return;
        }
        p->busy = true;
        p->error.clear();
        emit changed();
        m_client->answerForm(sid, p->id, answer);
    }
}
