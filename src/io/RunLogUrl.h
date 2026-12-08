// DeepSeek V4.1 Flash: a `mariadb://` run-log location (v0.1.2 item 3).
//
// Grammar:
//
//   mariadb://[user[:password]@]host[:port]/database[/log][?socket=PATH]
//
// The database is required; the log name defaults to "default". The optional
// `socket` parameter selects a Unix socket instead of a TCP connection, which
// is how a private test server is reached without a fixed port. User names,
// passwords, database names, log names and the socket path may be
// percent-encoded.
//
// display is the same location with the password removed. Every message that
// shows a run-log location must use runLogDisplayName(), so a password never
// reaches the terminal or a campaign log.
#pragma once

#include <string>

namespace pn {

struct RunLogUrl {
    bool valid = false;
    std::string error;

    std::string user;
    std::string password;
    std::string host;
    unsigned port = 3306;
    std::string database;
    std::string log;
    // DeepSeek V4.1 Flash: true when the URL named the log itself rather than
    // falling back to "default" (v0.1.3). Destructive maintenance refuses an
    // implicit default, so no command can delete a log the user did not name.
    bool explicitLog = false;
    std::string socket;
    std::string display;  // password redacted
};

bool isRunLogUrl(const std::string &path);

// Parses a URL. On failure, valid is false and error says what is wrong.
RunLogUrl parseRunLogUrl(const std::string &url);

// Returns the path itself for a file, and the redacted canonical URL for a
// `mariadb://` location. A malformed URL is redacted defensively.
std::string runLogDisplayName(const std::string &path);

// Redacts every `mariadb://user:password@...` inside a full command line, so
// the session line and the campaign log can keep the command without keeping
// a database password. Only the password component is replaced, with `***`;
// a URL without userinfo or without a colon before its `@` is unchanged.
std::string redactCommandLine(const std::string &text);

}  // namespace pn
