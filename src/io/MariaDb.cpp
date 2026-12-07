#include "io/MariaDb.h"

#ifdef MBT_HAVE_MARIADB
#include <mysql.h>
#endif

#include <cstring>

namespace pn {

struct MariaDb::Impl {
#ifdef MBT_HAVE_MARIADB
    MYSQL *db = nullptr;
#endif
};

#ifdef MBT_HAVE_MARIADB
namespace {

std::string serverError(MYSQL *db)
{
    const char *text = mysql_error(db);
    if (!text || *text == '\0')
        return "unknown MariaDB error";
    return std::string(text) + " (error " + std::to_string(mysql_errno(db)) + ")";
}

}  // namespace
#endif

MariaDb::MariaDb() = default;

MariaDb::~MariaDb()
{
    close();
    delete impl_;
}

bool MariaDb::open(const MariaDbConfig &config, std::string *error)
{
    close();
    lastMissingTable_ = false;
    lastUnknownColumn_ = false;
#ifdef MBT_HAVE_MARIADB
    MYSQL *db = mysql_init(nullptr);
    if (!db) {
        if (error)
            *error = "cannot allocate a MariaDB handle";
        return false;
    }

    unsigned connectTimeout = 10;
    mysql_options(db, MYSQL_OPT_CONNECT_TIMEOUT, &connectTimeout);
    mysql_options(db, MYSQL_SET_CHARSET_NAME, "utf8mb4");

    const char *user = config.user.empty() ? nullptr : config.user.c_str();
    const char *password = config.password.empty() ? nullptr : config.password.c_str();
    if (!mysql_real_connect(db, config.host.c_str(), user, password, config.database.c_str(),
                            config.port, config.socket.empty() ? nullptr : config.socket.c_str(),
                            0)) {
        if (error)
            *error = "cannot connect to MariaDB: " + serverError(db);
        mysql_close(db);
        return false;
    }
    if (mysql_set_character_set(db, "utf8mb4") != 0) {
        if (error)
            *error = "MariaDB refused the utf8mb4 character set: " + serverError(db);
        mysql_close(db);
        return false;
    }

    impl_ = new Impl;
    impl_->db = db;
    return true;
#else
    (void)config;
    if (error)
        *error = "this eggembt was built without libmariadb; only file run logs are available";
    return false;
#endif
}

void MariaDb::close()
{
#ifdef MBT_HAVE_MARIADB
    if (impl_ && impl_->db) {
        mysql_close(impl_->db);
        impl_->db = nullptr;
    }
#endif
    delete impl_;
    impl_ = nullptr;
}

bool MariaDb::exec(const std::string &sql, std::string *error)
{
    lastMissingTable_ = false;
    lastUnknownColumn_ = false;
#ifdef MBT_HAVE_MARIADB
    if (!impl_ || !impl_->db) {
        if (error)
            *error = "not connected to MariaDB";
        return false;
    }
    if (mysql_real_query(impl_->db, sql.data(), static_cast<unsigned long>(sql.size())) != 0) {
        lastMissingTable_ = mysql_errno(impl_->db) == 1146;  // ER_NO_SUCH_TABLE
        lastUnknownColumn_ = mysql_errno(impl_->db) == 1054;  // ER_BAD_FIELD_ERROR
        if (error)
            *error = serverError(impl_->db);
        return false;
    }
    // A statement can return rows (e.g. SHOW); drain them before the next
    // command, because the client protocol has one result queue.
    if (MYSQL_RES *result = mysql_store_result(impl_->db)) {
        mysql_free_result(result);
    } else if (mysql_field_count(impl_->db) != 0) {
        if (error)
            *error = serverError(impl_->db);
        return false;
    }
    return true;
#else
    (void)sql;
    if (error)
        *error = "this eggembt was built without libmariadb";
    return false;
#endif
}

bool MariaDb::select(const std::string &sql, std::vector<std::vector<std::string>> *rows,
                     std::string *error)
{
    lastMissingTable_ = false;
    lastUnknownColumn_ = false;
    rows->clear();
#ifdef MBT_HAVE_MARIADB
    if (!impl_ || !impl_->db) {
        if (error)
            *error = "not connected to MariaDB";
        return false;
    }
    if (mysql_real_query(impl_->db, sql.data(), static_cast<unsigned long>(sql.size())) != 0) {
        lastMissingTable_ = mysql_errno(impl_->db) == 1146;
        lastUnknownColumn_ = mysql_errno(impl_->db) == 1054;
        if (error)
            *error = serverError(impl_->db);
        return false;
    }
    MYSQL_RES *result = mysql_store_result(impl_->db);
    if (!result) {
        if (mysql_field_count(impl_->db) != 0) {
            if (error)
                *error = serverError(impl_->db);
            return false;
        }
        return true;  // a statement without a result set
    }
    const unsigned columns = mysql_num_fields(result);
    MYSQL_ROW row;
    while ((row = mysql_fetch_row(result)) != nullptr) {
        const unsigned long *lengths = mysql_fetch_lengths(result);
        std::vector<std::string> values;
        values.reserve(columns);
        for (unsigned i = 0; i < columns; ++i) {
            if (!row[i])
                values.emplace_back();
            else
                values.emplace_back(row[i], static_cast<std::size_t>(lengths[i]));
        }
        rows->push_back(std::move(values));
    }
    mysql_free_result(result);
    return true;
#else
    (void)sql;
    if (error)
        *error = "this eggembt was built without libmariadb";
    return false;
#endif
}

std::string MariaDb::literal(const std::string &value) const
{
    // storable() is the caller's contract. Escaping the common characters by
    // hand is only a fallback for a closed connection; an open connection uses
    // the server's own escaping, which understands the active character set.
    std::string escaped;
#ifdef MBT_HAVE_MARIADB
    if (impl_ && impl_->db) {
        std::vector<char> buffer(value.size() * 2 + 1);
        const unsigned long n = mysql_real_escape_string(impl_->db, buffer.data(), value.data(),
                                                         static_cast<unsigned long>(value.size()));
        escaped.assign(buffer.data(), static_cast<std::size_t>(n));
    } else
#endif
    {
        for (char c : value) {
            switch (c) {
            case '\'': escaped += "\\'"; break;
            case '\\': escaped += "\\\\"; break;
            case '\n': escaped += "\\n"; break;
            case '\r': escaped += "\\r"; break;
            case '\0': escaped += "\\0"; break;
            default: escaped += c; break;
            }
        }
    }
    return "'" + escaped + "'";
}

}  // namespace pn
