#include "engine/Protocol.h"

#include "engine/Json.h"

namespace pn {

namespace {

const char *typeName(ProtocolMessage::Type t)
{
    switch (t) {
    case ProtocolMessage::Type::Hello:            return "hello";
    case ProtocolMessage::Type::RunStarted:       return "run_started";
    case ProtocolMessage::Type::Event:            return "event";
    case ProtocolMessage::Type::PostMortemResult: return "post_mortem_result";
    case ProtocolMessage::Type::Fault:            return "fault";
    case ProtocolMessage::Type::StartRun:         return "start_run";
    case ProtocolMessage::Type::Stimulate:        return "stimulate";
    case ProtocolMessage::Type::PostMortem:       return "post_mortem";
    case ProtocolMessage::Type::Ack:              return "ack";  // DeepSeek V4.1 Flash
    case ProtocolMessage::Type::StopRun:          return "stop_run";
    case ProtocolMessage::Type::Shutdown:         return "shutdown";
    }
    return "shutdown";
}

bool parseType(const std::string &s, ProtocolMessage::Type &out)
{
    using T = ProtocolMessage::Type;
    for (T t : {T::Hello, T::RunStarted, T::Event, T::PostMortemResult, T::Fault, T::StartRun, T::Stimulate,
                T::PostMortem, T::Ack, T::StopRun, T::Shutdown}) {
        if (s == typeName(t)) {
            out = t;
            return true;
        }
    }
    return false;
}

bool setError(std::string *error, const std::string &text)
{
    if (error)
        *error = text;
    return false;
}

// Mandatory-field helpers: they report the field name on failure.
bool needString(const JsonValue &o, const char *key, std::string &out, std::string *error)
{
    const JsonValue *v = o.find(key);
    if (!v || !v->isString())
        return setError(error, std::string("missing string field \"") + key + "\"");
    out = v->asString();
    return true;
}

bool needBool(const JsonValue &o, const char *key, bool &out, std::string *error)
{
    const JsonValue *v = o.find(key);
    if (!v || !v->isBool())
        return setError(error, std::string("missing boolean field \"") + key + "\"");
    out = v->asBool();
    return true;
}

bool needInt(const JsonValue &o, const char *key, std::int64_t &out, std::string *error)
{
    const JsonValue *v = o.find(key);
    if (!v || !v->isNumber())
        return setError(error, std::string("missing number field \"") + key + "\"");
    out = static_cast<std::int64_t>(v->asNumber());
    return true;
}

std::int64_t optInt(const JsonValue &o, const char *key, std::int64_t fallback)
{
    const JsonValue *v = o.find(key);
    return (v && v->isNumber()) ? static_cast<std::int64_t>(v->asNumber()) : fallback;
}

std::string optString(const JsonValue &o, const char *key)
{
    const JsonValue *v = o.find(key);
    return (v && v->isString()) ? v->asString() : std::string();
}

}  // namespace

std::string encodeMessage(const ProtocolMessage &m)
{
    using T = ProtocolMessage::Type;
    JsonValue o = JsonValue::object();
    o.set("type", JsonValue::string(typeName(m.type)));

    switch (m.type) {
    case T::Hello:
        o.set("protocol", JsonValue::number(m.protocol));
        o.set("name", JsonValue::string(m.name));
        o.set("snapshot", JsonValue::boolean(m.snapshot));
        o.set("crash", JsonValue::boolean(m.crash));
        o.set("restart_ms", JsonValue::number(static_cast<double>(m.restartMs)));
        o.set("sync", JsonValue::boolean(m.syncCapable));  // DeepSeek V4.1 Flash
        if (!m.initials.empty()) {  // DeepSeek V4.1 Flash: the initial markings the agent can realise
            JsonValue initials = JsonValue::array();
            for (const std::string &name : m.initials)
                initials.push(JsonValue::string(name));
            o.set("initials", initials);
        }
        break;
    case T::RunStarted:
        o.set("ok", JsonValue::boolean(m.ok));
        if (!m.error.empty())
            o.set("error", JsonValue::string(m.error));
        break;
    case T::Event:
        if (m.run != 0)
            o.set("run", JsonValue::number(static_cast<double>(m.run)));
        o.set("kind", JsonValue::string(toString(m.kind)));
        if (!m.label.empty())
            o.set("label", JsonValue::string(m.label));
        if (!m.note.empty())  // DeepSeek V4.1 Flash: agent annotation (v0.1.3 item 2)
            o.set("note", JsonValue::string(m.note));
        if (!m.crashKind.empty())  // DeepSeek V4.1 Flash: v0.1.5 item 3
            o.set("crash_kind", JsonValue::string(m.crashKind));
        o.set("t", JsonValue::number(static_cast<double>(m.timestampMs)));
        o.set("seq", JsonValue::number(static_cast<double>(m.seq)));  // DeepSeek V4.1 Flash
        if (m.syncEvent)
            o.set("sync", JsonValue::boolean(true));  // DeepSeek V4.1 Flash: the SUT is held
        // DeepSeek V4.1 Flash: more events of the same atomic batch follow
        // (v0.2.2). An older tracker ignores the flag and sees single events.
        if (m.batchMore)
            o.set("more", JsonValue::boolean(true));
        break;
    case T::PostMortemResult: {
        o.set("id", JsonValue::number(static_cast<double>(m.id)));
        o.set("ok", JsonValue::boolean(m.ok));
        if (!m.error.empty())
            o.set("error", JsonValue::string(m.error));
        JsonValue files = JsonValue::array();
        for (const std::string &f : m.files)
            files.push(JsonValue::string(f));
        o.set("files", files);
        if (!m.stack.empty())
            o.set("stack", JsonValue::string(m.stack));
        break;
    }
    case T::Fault:
        // DeepSeek V4.1 Flash: a fault belongs to the run that caused it
        // (v0.2.2). The run is optional so that an older agent's fault is
        // still understood.
        if (m.run != 0)
            o.set("run", JsonValue::number(static_cast<double>(m.run)));
        o.set("message", JsonValue::string(m.error));
        break;
    case T::StartRun:
        o.set("run", JsonValue::number(static_cast<double>(m.run)));
        o.set("initial", JsonValue::string(m.initial));
        o.set("quiescence_ms", JsonValue::number(static_cast<double>(m.quiescenceMs)));
        if (!m.syncLabels.empty()) {  // DeepSeek V4.1 Flash: hold these labels
            JsonValue labels = JsonValue::array();
            for (const std::string &l : m.syncLabels)
                labels.push(JsonValue::string(l));
            o.set("sync_labels", labels);
        }
        break;
    case T::Stimulate:
        o.set("label", JsonValue::string(m.label));
        break;
    case T::PostMortem:
        o.set("id", JsonValue::number(static_cast<double>(m.id)));
        o.set("mode", JsonValue::string(m.mode == DumpMode::Crash ? "crash" : "snapshot"));
        break;
    case T::Ack:  // DeepSeek V4.1 Flash: the event seq of the run may go on
        o.set("run", JsonValue::number(static_cast<double>(m.run)));
        o.set("seq", JsonValue::number(static_cast<double>(m.seq)));
        break;
    case T::StopRun:
        o.set("reason", JsonValue::string(m.reason.empty() ? "finished" : m.reason));
        break;
    case T::Shutdown:
        break;
    }
    return o.dump();
}

bool decodeMessage(const std::string &line, ProtocolMessage &out, std::string *error)
{
    using T = ProtocolMessage::Type;
    JsonValue o;
    std::string parseError;
    if (!JsonValue::parse(line, o, &parseError))
        return setError(error, "malformed JSON: " + parseError);
    if (!o.isObject())
        return setError(error, "a message must be a JSON object");

    ProtocolMessage m;
    std::string typeText;
    if (!needString(o, "type", typeText, error))
        return false;
    if (!parseType(typeText, m.type))
        return setError(error, "unknown message type \"" + typeText + "\"");

    switch (m.type) {
    case T::Hello: {
        std::int64_t version = 0;
        if (!needInt(o, "protocol", version, error))
            return false;
        if (version != kProtocolVersion)
            return setError(error, "unsupported protocol version " + std::to_string(version));
        m.protocol = static_cast<int>(version);
        m.name = optString(o, "name");
        if (const JsonValue *v = o.find("snapshot"))
            m.snapshot = v->asBool();
        if (const JsonValue *v = o.find("crash"))
            m.crash = v->asBool();
        m.restartMs = optInt(o, "restart_ms", 0);
        if (const JsonValue *v = o.find("sync"))  // DeepSeek V4.1 Flash: optional capability
            m.syncCapable = v->asBool();
        if (const JsonValue *v = o.find("initials")) {  // DeepSeek V4.1 Flash
            if (v->isArray())
                for (const JsonValue &item : v->items())
                    if (item.isString())
                        m.initials.push_back(item.asString());
        }
        break;
    }
    case T::RunStarted:
        if (!needBool(o, "ok", m.ok, error))
            return false;
        m.error = optString(o, "error");
        break;
    case T::Event: {
        std::string kind;
        if (!needString(o, "kind", kind, error))
            return false;
        if (!parseEventKind(kind, m.kind))
            return setError(error, "unknown event kind \"" + kind + "\"");
        m.run = optInt(o, "run", 0);
        m.label = optString(o, "label");
        if (m.kind != EventKind::Quiescent && m.label.empty())
            return setError(error, "an observed or stimulated event needs a \"label\"");
        m.note = optString(o, "note");  // DeepSeek V4.1 Flash: agent annotation (v0.1.3 item 2)
        m.crashKind = optString(o, "crash_kind");  // DeepSeek V4.1 Flash: v0.1.5 item 3
        m.timestampMs = optInt(o, "t", 0);
        m.seq = optInt(o, "seq", 0);  // DeepSeek V4.1 Flash: 0 for a tracker that does not send it
        if (const JsonValue *v = o.find("sync"))
            m.syncEvent = v->asBool();
        if (const JsonValue *v = o.find("more"))  // DeepSeek V4.1 Flash: batch follows
            m.batchMore = v->asBool();
        break;
    }
    case T::PostMortemResult:
        if (!needInt(o, "id", m.id, error) || !needBool(o, "ok", m.ok, error))
            return false;
        m.error = optString(o, "error");
        m.stack = optString(o, "stack");
        if (const JsonValue *files = o.find("files")) {
            for (const JsonValue &f : files->items())
                if (f.isString())
                    m.files.push_back(f.asString());
        }
        break;
    case T::Fault:
        if (!needString(o, "message", m.error, error))
            return false;
        m.run = optInt(o, "run", 0);  // DeepSeek V4.1 Flash: 0 for an older agent
        break;
    case T::StartRun:
        if (!needString(o, "initial", m.initial, error))
            return false;
        m.run = optInt(o, "run", 0);
        m.quiescenceMs = optInt(o, "quiescence_ms", 0);
        if (const JsonValue *labels = o.find("sync_labels"))  // DeepSeek V4.1 Flash
            for (const JsonValue &l : labels->items())
                if (l.isString())
                    m.syncLabels.push_back(l.asString());
        break;
    case T::Stimulate:
        if (!needString(o, "label", m.label, error))
            return false;
        break;
    case T::PostMortem: {
        std::string mode;
        if (!needInt(o, "id", m.id, error) || !needString(o, "mode", mode, error))
            return false;
        if (mode == "snapshot")
            m.mode = DumpMode::Snapshot;
        else if (mode == "crash")
            m.mode = DumpMode::Crash;
        else
            return setError(error, "unknown post-mortem mode \"" + mode + "\"");
        break;
    }
    case T::Ack:  // DeepSeek V4.1 Flash
        if (!needInt(o, "seq", m.seq, error))
            return false;
        m.run = optInt(o, "run", 0);
        break;
    case T::StopRun:
        m.reason = optString(o, "reason");
        if (m.reason.empty())
            m.reason = "finished";
        break;
    case T::Shutdown:
        break;
    }
    out = std::move(m);
    return true;
}

}  // namespace pn
