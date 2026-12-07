// DeepSeek V4.1 Flash: a minimal MariaDB client (v0.1.2 item 3).
//
// The run log speaks SQL only when `--log` names a `mariadb://` URL. This
// wrapper keeps the dependency at the edge of the tool: without libmariadb it
// compiles to a stub whose open() names the missing support, and every file
// operation behaves exactly as before.
//
// The statements the log needs are simple enough to build with quoted
// literals. literal() rejects a string with an embedded NUL instead of letting
// mysql_real_escape_string() truncate it at the C boundary.
#pragma once

#include <string>
#include <vector>

namespace pn {

struct MariaDbConfig {
    std::string user;
    std::string password;
    std::string host = "localhost";
    unsigned port = 3306;
    std::string database;
    std::string socket;  // Unix socket path; empty means TCP or the default socket
};

class MariaDb {
public:
    MariaDb();
    ~MariaDb();
    MariaDb(const MariaDb &) = delete;
    MariaDb &operator=(const MariaDb &) = delete;

    bool open(const MariaDbConfig &config, std::string *error);
    void close();
    bool isOpen() const { return impl_ != nullptr; }

    // Executes a statement and discards any result rows.
    bool exec(const std::string &sql, std::string *error);

    // Runs a SELECT and returns every row; each column is text and SQL NULL
    // becomes an empty string. Only the first result set is read.
    bool select(const std::string &sql, std::vector<std::vector<std::string>> *rows,
                std::string *error);

    // True when the last exec()/select() failed because a table is missing.
    // The reader uses it to tell "no log was ever stored" from a broken
    // database.
    bool lastErrorWasMissingTable() const { return lastMissingTable_; }

    // True when the last exec()/select() failed because a column is missing.
    // The readers use it to fall back to the pre-versioning schema, and the
    // schema check uses it to treat an old table as legacy rather than broken.
    bool lastErrorWasUnknownColumn() const { return lastUnknownColumn_; }

    // Quotes a value as a SQL literal, including the surrounding quotes.
    std::string literal(const std::string &value) const;

    // True when the value can be stored: no NUL, because every statement is
    // passed through the C API as a NUL-terminated string.
    static bool storable(const std::string &value) {
        return value.find('\0') == std::string::npos;
    }

private:
    struct Impl;
    Impl *impl_ = nullptr;
    bool lastMissingTable_ = false;
    bool lastUnknownColumn_ = false;
};

}  // namespace pn
