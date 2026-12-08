#include "io/RunLogUrl.h"

#include <cctype>
#include <cstdlib>
#include <vector>

namespace pn {

namespace {

constexpr const char *kScheme = "mariadb://";
constexpr const char *kDefaultLog = "default";

bool startsWithScheme(const std::string &text)
{
    if (text.size() < std::char_traits<char>::length(kScheme))
        return false;
    for (std::size_t i = 0; i < std::char_traits<char>::length(kScheme); ++i)
        if (std::tolower(static_cast<unsigned char>(text[i])) != kScheme[i])
            return false;
    return true;
}

int hexValue(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

// Percent-decodes one component. A stray '%' is an error instead of being
// passed through: a password must never change meaning silently.
bool percentDecode(const std::string &text, std::string *out, std::string *error)
{
    out->clear();
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '%') {
            *out += text[i];
            continue;
        }
        if (i + 2 >= text.size()) {
            *error = "a percent sign is not followed by two hex digits";
            return false;
        }
        const int hi = hexValue(text[i + 1]);
        const int lo = hexValue(text[i + 2]);
        if (hi < 0 || lo < 0) {
            *error = "a percent sign is not followed by two hex digits";
            return false;
        }
        *out += static_cast<char>((hi << 4) | lo);
        i += 2;
    }
    return true;
}

bool checkName(const std::string &name, const char *what, std::string *error)
{
    if (name.empty()) {
        *error = std::string("missing ") + what;
        return false;
    }
    if (name.size() > 191) {
        *error = std::string(what) + " is longer than 191 characters";
        return false;
    }
    for (char c : name) {
        if (static_cast<unsigned char>(c) < 0x20) {
            *error = std::string(what) + " contains a control character";
            return false;
        }
    }
    return true;
}

std::string displayHost(const std::string &host)
{
    if (host.find(':') != std::string::npos)
        return "[" + host + "]";
    return host;
}

// Redacts anything that looks like `user:password@` when the URL does not
// parse, so an error message cannot print the password.
std::string redactMalformed(const std::string &url)
{
    const std::size_t scheme = url.find("://");
    if (scheme == std::string::npos)
        return url;
    const std::size_t begin = scheme + 3;
    const std::size_t at = url.rfind('@');
    if (at == std::string::npos || at < begin)
        return url;
    const std::size_t colon = url.find(':', begin);
    if (colon == std::string::npos || colon > at)
        return url;
    return url.substr(0, colon + 1) + "***" + url.substr(at);
}

void parseQuery(const std::string &query, RunLogUrl *url, std::string *error)
{
    std::size_t start = 0;
    while (start <= query.size()) {
        const std::size_t amp = query.find('&', start);
        const std::string pair =
            query.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
        if (!pair.empty()) {
            const std::size_t eq = pair.find('=');
            if (eq == std::string::npos) {
                *error = "query parameter \"" + pair + "\" has no value";
                return;
            }
            const std::string key = pair.substr(0, eq);
            std::string value;
            if (!percentDecode(pair.substr(eq + 1), &value, error))
                return;
            if (key == "socket") {
                if (value.empty()) {
                    *error = "the socket path is empty";
                    return;
                }
                url->socket = value;
            } else {
                *error = "unknown URL parameter \"" + key + "\"";
                return;
            }
        }
        if (amp == std::string::npos)
            break;
        start = amp + 1;
    }
}

}  // namespace

bool isRunLogUrl(const std::string &path)
{
    return startsWithScheme(path);
}

RunLogUrl parseRunLogUrl(const std::string &url)
{
    RunLogUrl out;
    if (!isRunLogUrl(url)) {
        out.error = "not a mariadb:// URL";
        return out;
    }

    std::string rest = url.substr(std::char_traits<char>::length(kScheme));

    std::string query;
    const std::size_t question = rest.find('?');
    if (question != std::string::npos) {
        query = rest.substr(question + 1);
        rest.erase(question);
    }

    const std::size_t slash = rest.find('/');
    if (slash == std::string::npos) {
        out.error = "missing /database after the host";
        return out;
    }
    std::string authority = rest.substr(0, slash);
    std::string path = rest.substr(slash + 1);

    std::string userinfo;
    const std::size_t at = authority.rfind('@');
    if (at != std::string::npos) {
        userinfo = authority.substr(0, at);
        authority = authority.substr(at + 1);
    }

    if (!userinfo.empty()) {
        const std::size_t colon = userinfo.find(':');
        std::string rawUser = userinfo.substr(0, colon);
        std::string rawPassword =
            colon == std::string::npos ? std::string() : userinfo.substr(colon + 1);
        if (!percentDecode(rawUser, &out.user, &out.error) ||
            !percentDecode(rawPassword, &out.password, &out.error))
            return out;
    }

    std::string rawHost;
    if (!authority.empty() && authority.front() == '[') {
        const std::size_t close = authority.find(']');
        if (close == std::string::npos) {
            out.error = "unterminated [IPv6] host";
            return out;
        }
        rawHost = authority.substr(1, close - 1);
        const std::string after = authority.substr(close + 1);
        if (!after.empty()) {
            if (after.front() != ':') {
                out.error = "unexpected text after the [IPv6] host";
                return out;
            }
            const std::string portText = after.substr(1);
            char *end = nullptr;
            const long port = std::strtol(portText.c_str(), &end, 10);
            if (portText.empty() || *end != '\0' || port < 1 || port > 65535) {
                out.error = "the port is not a number between 1 and 65535";
                return out;
            }
            out.port = static_cast<unsigned>(port);
        }
    } else {
        const std::size_t firstColon = authority.find(':');
        const std::size_t lastColon = authority.rfind(':');
        if (firstColon != std::string::npos && firstColon == lastColon) {
            rawHost = authority.substr(0, firstColon);
            const std::string portText = authority.substr(firstColon + 1);
            char *end = nullptr;
            const long port = std::strtol(portText.c_str(), &end, 10);
            if (portText.empty() || *end != '\0' || port < 1 || port > 65535) {
                out.error = "the port is not a number between 1 and 65535";
                return out;
            }
            out.port = static_cast<unsigned>(port);
        } else {
            // No colon, or several (an unbracketed IPv6 address).
            rawHost = authority;
        }
    }
    if (!percentDecode(rawHost, &out.host, &out.error))
        return out;
    if (out.host.empty())
        out.host = "localhost";

    // The database is the first path segment; the rest is the log name, so a
    // log may be named "regression/nightly" without a second parameter.
    const std::size_t dbEnd = path.find('/');
    const std::string rawDatabase = path.substr(0, dbEnd);
    const std::string rawLog =
        dbEnd == std::string::npos ? std::string() : path.substr(dbEnd + 1);
    if (!percentDecode(rawDatabase, &out.database, &out.error) ||
        !percentDecode(rawLog, &out.log, &out.error))
        return out;
    out.explicitLog = !out.log.empty();  // DeepSeek V4.1 Flash: v0.1.3
    if (out.log.empty())
        out.log = kDefaultLog;

    if (!checkName(out.database, "database name", &out.error) ||
        !checkName(out.log, "log name", &out.error))
        return out;

    if (!query.empty())
        parseQuery(query, &out, &out.error);
    if (!out.error.empty())
        return out;

    out.display = "mariadb://";
    if (!out.user.empty()) {
        out.display += out.user;
        out.display += '@';
    }
    out.display += displayHost(out.host);
    if (out.port != 3306)
        out.display += ":" + std::to_string(out.port);
    out.display += "/" + out.database + "/" + out.log;
    if (!out.socket.empty())
        out.display += "?socket=" + out.socket;

    out.valid = true;
    return out;
}

std::string runLogDisplayName(const std::string &path)
{
    if (!isRunLogUrl(path))
        return path;
    const RunLogUrl url = parseRunLogUrl(path);
    if (url.valid)
        return url.display;
    return redactMalformed(path);
}

std::string redactCommandLine(const std::string &text)
{
    std::string out;
    std::size_t pos = 0;
    const std::size_t schemeLength = std::char_traits<char>::length(kScheme);
    while (pos < text.size()) {
        const std::size_t scheme = text.find(kScheme, pos);
        if (scheme == std::string::npos) {
            out.append(text, pos, std::string::npos);
            break;
        }
        out.append(text, pos, scheme - pos);
        const std::size_t begin = scheme + schemeLength;
        std::size_t end = begin;
        while (end < text.size()) {
            const unsigned char c = static_cast<unsigned char>(text[end]);
            // A command-line URL ends at whitespace, at shell quoting, or at
            // the first character that cannot belong to its authority.
            if (std::isspace(c) || c == '\'' || c == '"' || c == '/' || c == '?' || c == ')' ||
                c == '(' || c == ';' || c == '&' || c == '|' || c == '<' || c == '>')
                break;
            ++end;
        }
        const std::string authority = text.substr(begin, end - begin);
        const std::size_t at = authority.rfind('@');
        const std::size_t colon = authority.find(':');
        if (at != std::string::npos && colon != std::string::npos && colon < at) {
            out.append(text, scheme, begin + colon + 1 - scheme);
            out += "***";
            out.append(text, begin + at, end - (begin + at));
        } else {
            out.append(text, scheme, end - scheme);
        }
        pos = end;
    }
    return out;
}

}  // namespace pn
