// DeepSeek V4.1 Flash: the debugger agent (TODO.md item 2, v0.1.2).
//
// This plug-in runs a system under test UNDER gdb, not in its own process and
// not with any source-level instrumentation. gdb supplies the instrumentation:
//
//   * a model label can be tied to a function (or file:line, or *address) with
//     --observe LABEL=SYMBOL. The breakpoint prints EGGEMBT_EVENT:<label> and
//     continues, so the event reaches the tracker in capture order.
//   * a stimulus label is written to the inferior's terminal (a pty) with
//     --input LABEL=TEXT; without a mapping the label itself is written as a
//     line. The SUT reads it from standard input as usual.
//   * a SIGSEGV, SIGABRT, SIGBUS, SIGILL, SIGFPE or SIGSYS is a real death,
//     even in an optimised binary: gdb stops the inferior and the agent pushes
//     the Died event. A normal exit is a death too.
//   * a post-mortem interrupts the inferior, reads a backtrace with
//     -stack-list-frames and, when gcore is available, writes a core file. A
//     Crash post-mortem ends the inferior; a Snapshot one resumes it.
//
// The SUT is otherwise untouched: no wrapper object, no logging calls, no
// rebuild with a special macro. The model is the only description of what the
// labels mean; this file maps them to symbols and input text on the command
// line. Optimised code is fine for function-entry breakpoints; a line or
// address breakpoint is the tool for a point inside a function that the
// optimiser moved.
//
// Example (the demo shipped in examples/gdb):
//
//   eggembt run examples/gdb/coffee-crash.json
//     --agent "gdb-agent --program ./build/gdb-demo-sut
//              --observe coffee.served=brew_coffee
//              --input coin=coin --input brew=brew --input crash=crash"
//
// LIMITS. gdb must be installed and allowed to ptrace its own child (the
// normal case). Breakpoints need symbols: compile with -g. A stripped binary
// can still be driven by address breakpoints (*0x...), but the addresses must
// be supplied by the user. The pty is line-oriented: the SUT is expected to
// read text lines, which keeps the adapter honest about a real console. The
// agent does not claim event acknowledgements, so synchronized events are not
// held.
//
// The implementation speaks gdb's machine interface (MI2) over pipes. One
// reader thread parses gdb's records; a second reads the inferior's terminal,
// and a third watches quiescence. The Session's calls (start, stimulate,
// post-mortem, stop) are serialized by AgentServer, which is what lets the
// command/reply protocol stay simple.

#include "engine/AgentServer.h"
#include "engine/SutPlugin.h"
#include "io/Transports.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <algorithm>  // DeepSeek V4.1 Flash: the per-label breakpoint candidates
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef MBT_POSIX_IO

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

namespace {

using namespace pn;

// ---------------------------------------------------------------------------
// Small POSIX helpers
// ---------------------------------------------------------------------------

bool writeAll(int fd, const std::string &data)
{
    std::size_t done = 0;
    while (done < data.size()) {
        const ssize_t n = ::write(fd, data.data() + done, data.size() - done);
        if (n > 0) {
            done += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            pollfd p{fd, POLLOUT, 0};
            if (::poll(&p, 1, 1000) > 0)
                continue;
        }
        return false;
    }
    return true;
}

// Decodes the C string gdb puts in ~"...", &"...", and @... records.
std::string cUnescape(const std::string &text)
{
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c != '\\' || i + 1 >= text.size()) {
            out += c;
            continue;
        }
        const char e = text[++i];
        switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case 'a': out += '\a'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'v': out += '\v'; break;
        case '\\': out += '\\'; break;
        case '"': out += '"'; break;
        case '\'': out += '\''; break;
        case 'x': {
            unsigned value = 0;
            int digits = 0;
            while (i + 1 < text.size() && digits < 2 && std::isxdigit(static_cast<unsigned char>(text[i + 1]))) {
                const char h = text[++i];
                value = value * 16 + (h >= '0' && h <= '9' ? h - '0' : (h | 0x20) - 'a' + 10);
                ++digits;
            }
            out += static_cast<char>(value);
            break;
        }
        default:
            if (e >= '0' && e <= '7') {
                unsigned value = static_cast<unsigned>(e - '0');
                int digits = 1;
                while (i + 1 < text.size() && digits < 3 && text[i + 1] >= '0' && text[i + 1] <= '7') {
                    value = value * 8 + static_cast<unsigned>(text[++i] - '0');
                    ++digits;
                }
                out += static_cast<char>(value);
            } else {
                out += e;
            }
        }
    }
    return out;
}

// Quotes a string for an MI command argument (the command itself is a line of
// text; MI uses C-style double quotes and backslash escapes).
std::string miQuote(const std::string &text)
{
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\')
            out += '\\';
        out += c;
    }
    out += '"';
    return out;
}

// Reads one MI field value (a quoted C string) from a record.
std::string miField(const std::string &record, const std::string &key)
{
    const std::string needle = key + "=\"";
    const std::size_t at = record.find(needle);
    if (at == std::string::npos)
        return {};
    const std::size_t begin = at + needle.size();
    std::size_t end = begin;
    while (end < record.size()) {
        if (record[end] == '\\' && end + 1 < record.size()) {
            end += 2;
            continue;
        }
        if (record[end] == '"')
            break;
        ++end;
    }
    return cUnescape(record.substr(begin, end - begin));
}

// ---------------------------------------------------------------------------
// The inferior's terminal: a pty, so a normal console program can be driven
// without knowing that a debugger is attached.
// ---------------------------------------------------------------------------

class Pty {
public:
    ~Pty() { close(); }

    bool open(std::string *error)
    {
        close();
        master_ = ::posix_openpt(O_RDWR | O_NOCTTY);
        if (master_ < 0 || ::grantpt(master_) != 0 || ::unlockpt(master_) != 0) {
            *error = "cannot create a pseudo-terminal";
            close();
            return false;
        }
        char name[256];
        if (::ptsname_r(master_, name, sizeof name) != 0) {
            *error = "cannot name the pseudo-terminal";
            close();
            return false;
        }
        name_ = name;
        slave_ = ::open(name_.c_str(), O_RDWR | O_NOCTTY);
        if (slave_ < 0) {
            *error = "cannot open the pseudo-terminal";
            close();
            return false;
        }
        // No echo: the SUT's own output is the only evidence we want. Keep
        // canonical mode, because the adapter is line-oriented.
        termios t;
        if (::tcgetattr(slave_, &t) == 0) {
            t.c_lflag &= static_cast<tcflag_t>(~ECHO);
            ::tcsetattr(slave_, TCSANOW, &t);
        }
        const int flags = ::fcntl(master_, F_GETFL, 0);
        if (flags >= 0)
            ::fcntl(master_, F_SETFL, flags | O_NONBLOCK);
        return true;
    }

    void close()
    {
        if (master_ >= 0)
            ::close(master_);
        if (slave_ >= 0)
            ::close(slave_);
        master_ = slave_ = -1;
        name_.clear();
    }

    int master() const { return master_; }
    const std::string &name() const { return name_; }

    void flushInput()
    {
        if (master_ >= 0)
            ::tcflush(master_, TCIOFLUSH);
    }

    bool writeLine(const std::string &text)
    {
        if (master_ < 0)
            return false;
        return writeAll(master_, text);
    }

    // Drains the terminal. Every complete line is passed to `line`; bytes
    // without a newline stay in the buffer until more arrive.
    void readLoop(const std::atomic<bool> &stop, const std::function<void(const std::string &)> &line)
    {
        std::string pending;
        while (!stop.load()) {
            pollfd p{master_, POLLIN, 0};
            const int ready = ::poll(&p, 1, 100);
            if (ready <= 0)
                continue;
            char buffer[4096];
            const ssize_t n = ::read(master_, buffer, sizeof buffer);
            if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                    continue;
                if (errno == EIO)
                    continue;  // no inferior has the slave open at the moment
                break;
            }
            if (n == 0)
                continue;
            pending.append(buffer, static_cast<std::size_t>(n));
            std::size_t nl;
            while ((nl = pending.find('\n')) != std::string::npos) {
                std::string one = pending.substr(0, nl);
                pending.erase(0, nl + 1);
                if (!one.empty() && one.back() == '\r')
                    one.pop_back();
                if (!one.empty())
                    line(one);
            }
            if (pending.size() > 64 * 1024)
                pending.clear();
        }
    }

private:
    int master_ = -1;
    int slave_ = -1;
    std::string name_;
};

// ---------------------------------------------------------------------------
// gdb's machine interface
// ---------------------------------------------------------------------------

class GdbMi {
public:
    ~GdbMi() { shutdown(); }

    bool start(const std::string &gdb, const std::string &program, const std::vector<std::string> &args,
               std::string *error)
    {
        int in[2], out[2];
        if (::pipe(in) != 0 || ::pipe(out) != 0) {
            *error = "cannot create the gdb pipes";
            return false;
        }

        std::vector<std::string> argv;
        argv.push_back(gdb);
        argv.push_back("--interpreter=mi2");
        argv.push_back("--quiet");
        argv.push_back("--nx");
        argv.push_back(program);
        argv.insert(argv.end(), args.begin(), args.end());

        std::vector<char *> raw;
        raw.reserve(argv.size() + 1);
        for (std::string &a : argv)
            raw.push_back(const_cast<char *>(a.c_str()));
        raw.push_back(nullptr);

        pid_ = ::fork();
        if (pid_ < 0) {
            *error = "cannot fork gdb";
            ::close(in[0]);
            ::close(in[1]);
            ::close(out[0]);
            ::close(out[1]);
            return false;
        }
        if (pid_ == 0) {
            ::dup2(in[0], STDIN_FILENO);
            ::dup2(out[1], STDOUT_FILENO);
            ::dup2(out[1], STDERR_FILENO);
            ::close(in[0]);
            ::close(in[1]);
            ::close(out[0]);
            ::close(out[1]);
            ::execvp(raw[0], raw.data());
            std::fprintf(stderr, "gdb-agent: cannot execute %s: %s\n", raw[0], std::strerror(errno));
            _exit(127);
        }
        ::close(in[0]);
        ::close(out[1]);
        inFd_ = in[1];
        outFd_ = out[0];
        reader_ = std::thread([this] { readerLoop(); });
        return true;
    }

    // Sends one command and waits for its ^done/^error/^running result. The
    // caller must not hold `commandMutex_`. `console`, when given, receives the
    // ~ (console) and & (log) text the command produced -- the debugger's
    // stdout/stderr, which the gdb agent records in the run log (v0.1.3 item 2).
    bool command(const std::string &cmd, std::string *result, std::string *error, int timeoutMs = 10000,
                 std::string *console = nullptr)
    {
        std::lock_guard<std::mutex> sendLock(commandMutex_);
        if (debug)
            std::fprintf(stderr, "gdb-agent: >> %s\n", cmd.c_str());
        {
            std::lock_guard<std::mutex> lock(resultMutex_);
            haveResult_ = false;
            lastOk_ = false;
            lastResult_.clear();
            lastError_.clear();
            lastConsole_.clear();
        }
        if (inFd_ < 0 || dead_.load()) {
            *error = "gdb is not running";
            return false;
        }
        if (!writeAll(inFd_, cmd + "\n")) {
            *error = "cannot write to gdb";
            return false;
        }
        std::unique_lock<std::mutex> lock(resultMutex_);
        if (!resultCv_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                                [this] { return haveResult_ || dead_.load(); })) {
            *error = "gdb did not answer: " + cmd;
            return false;
        }
        if (!haveResult_) {
            *error = "gdb exited while answering: " + cmd;
            return false;
        }
        if (result)
            *result = lastResult_;
        if (console)
            *console = lastConsole_;
        if (!lastOk_) {
            *error = lastError_.empty() ? ("gdb refused: " + cmd) : lastError_;
            return false;
        }
        return true;
    }

    bool running() const { return running_.load(); }

    bool waitForStop(int timeoutMs)
    {
        std::unique_lock<std::mutex> lock(stateMutex_);
        return stateCv_.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                                 [this] { return stopped_.load() || dead_.load(); });
    }

    void clearStop()
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        stopped_ = false;
    }

    bool dead() const { return dead_.load(); }

    std::function<void(const std::string &)> onOutputLine;  // a line from the inferior's pty
    // reason is the MI reason ("signal-received", "exited-normally", ...);
    // signal is the signal name when present; meaning is gdb's
    // signal-meaning; core is the MI core field when gdb reports one; code is
    // the exit code or -1; bkptno is the breakpoint number for a breakpoint
    // stop. DeepSeek V4.1 Flash: the extra fields let the agent name the kind
    // of crash instead of only its signal (v0.1.4 item 4).
    std::function<void(const std::string &, const std::string &, const std::string &,
                       const std::string &, int, const std::string &)>
        onStop;
    bool debug = false;

    void setInterruptExpected(bool expected) { interruptExpected_ = expected; }

    void shutdown()
    {
        if (shuttingDown_.exchange(true))
            return;
        if (inFd_ >= 0) {
            writeAll(inFd_, "-gdb-exit\n");
            ::close(inFd_);
            inFd_ = -1;
        }
        if (reader_.joinable())
            reader_.join();
        if (pid_ > 0) {
            int status = 0;
            for (int i = 0; i < 20 && ::waitpid(pid_, &status, WNOHANG) == 0; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (::waitpid(pid_, &status, WNOHANG) == 0)
                ::kill(pid_, SIGKILL);
            pid_ = -1;
        }
        if (outFd_ >= 0) {
            ::close(outFd_);
            outFd_ = -1;
        }
    }

private:
    void readerLoop()
    {
        std::string pending;
        char buffer[8192];
        while (!shuttingDown_.load()) {
            const ssize_t n = ::read(outFd_, buffer, sizeof buffer);
            if (n <= 0) {
                if (n < 0 && errno == EINTR)
                    continue;
                break;
            }
            pending.append(buffer, static_cast<std::size_t>(n));
            std::size_t nl;
            while ((nl = pending.find('\n')) != std::string::npos) {
                std::string line = pending.substr(0, nl);
                pending.erase(0, nl + 1);
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                handleLine(line);
            }
        }
        dead_ = true;
        {
            std::lock_guard<std::mutex> lock(resultMutex_);
            resultCv_.notify_all();
        }
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            stateCv_.notify_all();
        }
    }

    void handleLine(const std::string &line)
    {
        if (debug && !line.empty() && line != "(gdb)")
            std::fprintf(stderr, "gdb-agent: << %s\n", line.c_str());
        if (line.empty() || line == "(gdb)")
            return;
        const char type = line[0];
        if (type == '~' || type == '&' || type == '@') {
            // MI records are ~"TEXT", &"TEXT" or @"TEXT": strip the quotes
            // before decoding the C escapes inside.
            std::string body = line.substr(1);
            if (!body.empty() && body.front() == '"')
                body.erase(body.begin());
            if (!body.empty() && body.back() == '"')
                body.pop_back();
            const std::string text = cUnescape(body);
            // DeepSeek V4.1 Flash: gdb's console (~) and log (&) streams are
            // the command's stdout/stderr. The command that is waiting for its
            // ^done receives them (v0.1.3 item 2).
            if (type == '~' || type == '&') {
                std::lock_guard<std::mutex> lock(resultMutex_);
                lastConsole_ += text;
            }
            std::size_t start = 0;
            while (start <= text.size()) {
                const std::size_t nl = text.find('\n', start);
                const std::string one = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
                if (onOutputLine && type == '@' && !one.empty())
                    onOutputLine(one);
                if (nl == std::string::npos)
                    break;
                start = nl + 1;
            }
            return;
        }
        if (type == '^') {
            std::lock_guard<std::mutex> lock(resultMutex_);
            lastResult_ = line;
            lastOk_ = line.rfind("^done", 0) == 0 || line.rfind("^running", 0) == 0 ||
                       line.rfind("^connected", 0) == 0;
            lastError_ = miField(line, "msg");
            if (line.rfind("^running", 0) == 0) {
                running_ = true;
                stopped_ = false;
            }
            haveResult_ = true;
            resultCv_.notify_all();
            return;
        }
        if (type == '*') {
            if (line.rfind("*running", 0) == 0) {
                running_ = true;
                stopped_ = false;
                return;
            }
            if (line.rfind("*stopped", 0) != 0)
                return;
            const std::string reason = miField(line, "reason");
            const std::string signal = miField(line, "signal-name");
            const std::string meaning = miField(line, "signal-meaning");
            const std::string core = miField(line, "core");
            const std::string bkptno = miField(line, "bkptno");
            int code = -1;
            const std::string exitCode = miField(line, "exit-code");
            if (!exitCode.empty())
                code = std::atoi(exitCode.c_str());
            running_ = false;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                stopped_ = true;
                stateCv_.notify_all();
            }
            if (reason == "signal-received" && signal == "SIGINT" && interruptExpected_.exchange(false))
                return;  // our own interrupt, not a death
            if (onStop)
                onStop(reason, signal, meaning, core, code, bkptno);
        }
    }

    pid_t pid_ = -1;
    int inFd_ = -1;
    int outFd_ = -1;
    std::thread reader_;
    std::atomic<bool> shuttingDown_{false};
    std::atomic<bool> dead_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> stopped_{false};
    std::atomic<bool> interruptExpected_{false};

    std::mutex commandMutex_;
    std::mutex resultMutex_;
    std::condition_variable resultCv_;
    bool haveResult_ = false;
    bool lastOk_ = false;
    std::string lastResult_;
    std::string lastError_;
    std::string lastConsole_;  // DeepSeek V4.1 Flash: ~/& output of the current command

    std::mutex stateMutex_;
    std::condition_variable stateCv_;
};

// ---------------------------------------------------------------------------
// The plug-in
// ---------------------------------------------------------------------------

struct Options {
    std::string gdb = "gdb";
    std::string program;
    std::vector<std::string> args;
    std::string initial = "start";
    std::string chdir;
    std::string dumpDir;
    bool stdoutEvents = false;
    bool debug = false;
    // DeepSeek V4.1 Flash: several locations may name one label (v0.1.3 item
    // 1.3); every location that resolves is set, and each hit reports the label.
    std::vector<std::pair<std::string, std::string>> observe;  // model label -> gdb location
    // Commands run at every breakpoint hit of a label, in the order given
    // (v0.1.3 item 2). Their console output travels with the Observed event.
    std::map<std::string, std::vector<std::string>> commands;
    std::map<std::string, std::string> input;    // model label -> terminal line
};

std::string decodeEscapes(const std::string &text)
{
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\' || i + 1 >= text.size()) {
            out += text[i];
            continue;
        }
        const char e = text[++i];
        switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        case '\\': out += '\\'; break;
        default: out += e; break;
        }
    }
    return out;
}

bool validLabel(const std::string &label)
{
    if (label.empty())
        return false;
    for (char c : label)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-' || c == ':' ||
              c == '/' || c == ' '))
            return false;
    return true;
}

// DeepSeek V4.1 Flash: the structured death category (v0.1.5 item 3). The
// label stays human-readable; this field lets a JSON consumer group crashes
// without parsing it. A signal we do not name keeps the generic "signal".
std::string crashKindOf(const std::string &reason, const std::string &signal)
{
    if (reason == "exited-normally" || reason == "exited")
        return "normal-exit";
    if (reason != "signal-received" && reason != "exited-signalled")
        return "other";
    if (signal == "SIGSEGV")
        return "segfault";
    if (signal == "SIGABRT")
        return "abort";
    if (signal == "SIGBUS")
        return "bus-error";
    if (signal == "SIGILL")
        return "illegal-instruction";
    if (signal == "SIGFPE")
        return "floating-point-exception";
    if (signal == "SIGSYS")
        return "bad-system-call";
    return "signal";
}

class GdbAgent : public ISutPlugin {
public:
    explicit GdbAgent(Options options) : opt_(std::move(options)) {}

    ~GdbAgent() override
    {
        endRun();
        outputStop_ = true;
        if (output_.joinable())
            output_.join();
        gdb_.shutdown();
    }

    bool start(std::string *error)
    {
        if (!pty_.open(error))
            return false;
        if (!gdb_.start(opt_.gdb, opt_.program, opt_.args, error))
            return false;
        gdb_.debug = opt_.debug;
        gdb_.onStop = [this](const std::string &reason, const std::string &signal,
                             const std::string &meaning, const std::string &core, int code,
                             const std::string &bkptno) {
            onStopped(reason, signal, meaning, core, code, bkptno);
        };
        gdb_.onOutputLine = [this](const std::string &line) {
            if (opt_.stdoutEvents)
                push(EventKind::Observed, line);
        };
        outputStop_ = false;
        output_ = std::thread([this] {
            pty_.readLoop(outputStop_, [this](const std::string &line) {
                if (opt_.stdoutEvents)
                    push(EventKind::Observed, line);
            });
        });

        std::string result;
        // mi-async keeps gdb reading MI commands while the inferior runs; without
        // it -exec-continue blocks the command loop and -exec-interrupt is never
        // read (v0.1.2 item 2).
        for (const char *cmd : {"-gdb-set confirm off", "-gdb-set mi-async on", "-gdb-set pagination off",
                                "-gdb-set width 0", "-gdb-set height 0"}) {
            if (!gdb_.command(cmd, &result, error))
                return false;
        }
        if (!gdb_.command("-inferior-tty-set " + miQuote(pty_.name()), &result, error))
            return false;
        if (!opt_.chdir.empty() &&
            !gdb_.command("-environment-cd " + miQuote(opt_.chdir), &result, error))
            return false;

        // DeepSeek V4.1 Flash: several candidate locations for one label are
        // allowed (v0.1.3 item 1.3). A location that does not resolve is only
        // fatal when no location for that label did; otherwise it is a warning,
        // so a function and a source line can cover the optimiser's choice.
        struct FailedLocation {
            std::string label;
            std::string location;
            std::string error;
        };
        std::map<std::string, std::size_t> resolved;
        std::vector<FailedLocation> failures;
        std::vector<std::string> observedLabels;
        for (const auto &pair : opt_.observe) {
            if (std::find(observedLabels.begin(), observedLabels.end(), pair.first) == observedLabels.end())
                observedLabels.push_back(pair.first);
            std::string inserted;
            std::string insertError;
            if (!gdb_.command("-break-insert " + miQuote(pair.second), &inserted, &insertError)) {
                failures.push_back({pair.first, pair.second, insertError});
                continue;
            }
            const std::string number = miField(inserted, "number");
            if (number.empty()) {
                failures.push_back({pair.first, pair.second, "gdb did not number the breakpoint"});
                continue;
            }
            breakpoints_[number] = pair.first;
            ++resolved[pair.first];
        }
        for (const std::string &label : observedLabels) {
            if (resolved[label] > 0)
                continue;
            std::string why = "no location resolved";
            for (const FailedLocation &f : failures)
                if (f.label == label) {
                    why = f.error;
                    break;
                }
            *error = "cannot set a breakpoint for \"" + label + "\": " + why;
            return false;
        }
        // A failed candidate is only a warning when another location of the
        // same label resolved: the label is observed, the candidate is not.
        for (const FailedLocation &f : failures)
            if (resolved[f.label] > 0)
                std::fprintf(stderr, "gdb-agent: warning: breakpoint for \"%s\" at %s not set: %s\n",
                             f.label.c_str(), f.location.c_str(), f.error.c_str());
        for (const auto &entry : opt_.commands) {
            if (std::find(observedLabels.begin(), observedLabels.end(), entry.first) == observedLabels.end()) {
                *error = "commands were given for \"" + entry.first + "\" but no --observe names that label";
                return false;
            }
        }
        return true;
    }

    PluginCapabilities capabilities() const override
    {
        PluginCapabilities caps;
        caps.snapshot = true;  // interrupt + backtrace + gcore
        caps.crash = true;     // the same, then the inferior is killed
        caps.restartMs = 200;
        caps.initialMarkings = {opt_.initial};
        return caps;
    }

    bool startRun(const std::string &initialMarking, const PluginRunOptions &options, EventQueue &events,
                  std::string *error) override
    {
        if (hasActiveRun())
            endRun();
        if (initialMarking != opt_.initial) {
            *error = "the gdb agent starts only in \"" + opt_.initial + "\"";
            return false;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            events_ = &events;
            quiescenceMs_ = options.quiescenceTimeoutMs;
            dead_ = false;
            fault_.clear();
            start_ = std::chrono::steady_clock::now();
            lastEvent_ = start_;
            quiescentSent_ = false;
            workerStop_ = false;
            driverStop_ = false;
            needContinue_ = false;
            stoppedAtBreakpoint_ = false;
            pendingBreakpointLabel_.clear();
            lastStopReason_.clear();
            lastStopSignal_.clear();
            runActive_ = true;
        }
        worker_ = std::thread([this] { watchQuiescence(); });
        driver_ = std::thread([this] { driveContinues(); });

        pty_.flushInput();
        gdb_.clearStop();
        std::string result;
        if (!gdb_.command("-exec-run", &result, error, 20000)) {
            std::lock_guard<std::mutex> lock(mutex_);
            runActive_ = false;
            dead_ = true;
            *error = "gdb could not start the program: " + *error;
            return false;
        }
        return true;
    }

    bool stimulate(const std::string &label, std::string *error) override
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!events_ || !runActive_) {
                *error = "no run is active";
                return false;
            }
            if (dead_) {
                *error = "the SUT is dead";
                return false;
            }
        }
        auto it = opt_.input.find(label);
        std::string text = it == opt_.input.end() ? label : it->second;
        if (text.empty() || text.back() != '\n')
            text += '\n';
        // Push before the write: the breakpoint for the SUT's answer can fire
        // on the gdb reader thread as soon as the write lands, and the tracker
        // must see the stimulus first (v0.1.2 item 2).
        push(EventKind::Stimulated, label);
        if (!pty_.writeLine(text)) {
            *error = "cannot write \"" + label + "\" to the SUT's terminal";
            return false;
        }
        return true;
    }

    void acknowledgeEvent(std::uint64_t) override {}  // eventAcks is false

    PostMortem postMortem(DumpMode mode) override
    {
        std::lock_guard<std::mutex> lock(postMortemMutex_);
        PostMortem pm;
        if (!started()) {
            pm.error = "no run is active";
            return pm;
        }
        if (gdb_.running()) {
            gdb_.setInterruptExpected(true);
            std::string error;
            if (!gdb_.command("-exec-interrupt", nullptr, &error, 5000)) {
                gdb_.setInterruptExpected(false);
                pm.error = "cannot interrupt the SUT: " + error;
                return pm;
            }
            if (!gdb_.waitForStop(5000)) {
                pm.error = "the SUT did not stop for the post-mortem";
                return pm;
            }
        }

        std::string frames;
        std::string error;
        if (!gdb_.command("-stack-list-frames", &frames, &error, 10000)) {
            pm.error = "cannot read the backtrace: " + error;
        } else {
            pm.stackText = formatFrames(frames);
        }

        // gcore writes a real core file. It is optional: the backtrace alone is
        // a useful post-mortem, so a missing gcore is not fatal.
        const std::string core = corePath();
        if (!core.empty()) {
            std::string ignored;
            gdb_.command("-interpreter-exec console " + miQuote("gcore " + core), &ignored, &error, 60000);
            struct stat st;
            if (::stat(core.c_str(), &st) == 0 && st.st_size > 0)
                pm.files.push_back(core);
        }

        if (mode == DumpMode::Crash) {
            killInferior();
            {
                std::lock_guard<std::mutex> lock(mutex_);
                dead_ = true;
            }
        } else if (!gdb_.dead()) {
            // A snapshot resumes the SUT through the same driver thread that
            // handles breakpoint hits, so two resumes can never race.
            bool fatalStop = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                fatalStop = lastStopReason_ == "signal-received" && lastStopSignal_ != "SIGINT";
                if (!fatalStop)
                    needContinue_ = true;
            }
            if (!fatalStop)
                driverCv_.notify_all();
        }
        pm.ok = !pm.stackText.empty() || !pm.files.empty();
        if (!pm.ok && pm.error.empty())
            pm.error = "gdb returned neither a backtrace nor a core file";
        return pm;
    }

    void stopRun(StopReason) override
    {
        endRun();
        std::lock_guard<std::mutex> lock(mutex_);
        dead_ = true;
    }

    std::string pollFault() override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (gdb_.dead() && events_ != nullptr)
            return "gdb exited unexpectedly";
        return fault_;
    }

private:
    // Ends the current run: no event may be pushed after this returns. The
    // inferior is killed; the gdb process and the terminal stay alive for the
    // next run.
    void endRun()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            workerStop_ = true;
            driverStop_ = true;
            runActive_ = false;
        }
        workerCv_.notify_all();
        driverCv_.notify_all();
        if (worker_.joinable())
            worker_.join();
        if (driver_.joinable())
            driver_.join();
        {
            std::lock_guard<std::mutex> lock(mutex_);
            events_ = nullptr;
            needContinue_ = false;
            pendingBreakpointLabel_.clear();
            stoppedAtBreakpoint_ = false;
        }
        std::string ignored;
        if (gdb_.running()) {
            gdb_.setInterruptExpected(true);
            gdb_.command("-exec-interrupt", &ignored, &ignored, 2000);
            gdb_.waitForStop(2000);
        }
        killInferior();
        gdb_.clearStop();
    }

    // gdb has no -exec-kill MI command; "kill" is a console command. It fails
    // harmlessly when no inferior exists, so its answer is ignored.
    void killInferior()
    {
        std::string ignored;
        gdb_.command("-interpreter-exec console " + miQuote("kill"), &ignored, &ignored, 5000);
        gdb_.clearStop();
    }
    bool started() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return events_ != nullptr;
    }

    bool hasActiveRun() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return events_ != nullptr;
    }

    void onStopped(const std::string &reason, const std::string &signal, const std::string &meaning,
                   const std::string &core, int code, const std::string &bkptno)
    {
        bool active = false;
        bool alreadyDead = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            active = runActive_ && events_ != nullptr;
            alreadyDead = dead_;
        }
        if (!active || alreadyDead)
            return;
        if (opt_.debug)
            std::fprintf(stderr,
                         "gdb-agent: stop reason=%s signal=%s meaning=%s core=%s code=%d bkpt=%s\n",
                         reason.c_str(), signal.c_str(), meaning.c_str(), core.c_str(), code,
                         bkptno.c_str());
        if (reason == "breakpoint-hit") {
            // A plain breakpoint stops the inferior. The stop is the
            // observation, but the Observed event is pushed by the driver
            // thread: the commands of this label, if any, must run while the
            // SUT is stopped, and this reader thread is what delivers their
            // answers (v0.1.3 item 2). The driver then resumes the SUT. No
            // `continue` lives in gdb's breakpoint commands, because it would
            // block gdb's MI loop (v0.1.2 item 2).
            std::string label;
            const auto it = breakpoints_.find(bkptno);
            if (it != breakpoints_.end())
                label = it->second;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                pendingBreakpointLabel_ = label;
                stoppedAtBreakpoint_ = true;
                lastStopReason_ = reason;
                needContinue_ = true;
            }
            driverCv_.notify_all();
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stoppedAtBreakpoint_ = false;
            lastStopReason_ = reason;
            lastStopSignal_ = signal;
        }
        // DeepSeek V4.1 Flash: name the kind of death, not just its signal
        // (v0.1.4 item 4). The label is what the session puts into the run's
        // outcome detail and reports; the note keeps gdb's full stop record
        // in the run log.
        const auto signalText = [&] {
            if (signal.empty())
                return std::string("a signal");
            std::string text = signal;
            if (!meaning.empty())
                text += " (" + meaning + ")";
            return text;
        };
        const auto deathNote = [&] {
            std::string note = "gdb stop: reason=" + reason;
            if (!signal.empty())
                note += " signal=" + signal;
            if (!meaning.empty())
                note += " meaning=" + meaning;
            if (!core.empty())
                note += " core=" + core;
            if (code >= 0)
                note += " exit-code=" + std::to_string(code);
            if (!bkptno.empty())
                note += " bkptno=" + bkptno;
            return note;
        };
        if (reason == "signal-received") {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                dead_ = true;
            }
            push(EventKind::Died, signal.empty() ? std::string("signal") : signalText(),
                 deathNote(), crashKindOf(reason, signal));
            return;
        }
        if (reason == "exited-normally" || reason == "exited") {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                dead_ = true;
            }
            push(EventKind::Died,
                 "process exited" + (code >= 0 ? " with code " + std::to_string(code) : ""),
                 deathNote(), crashKindOf(reason, signal));
            return;
        }
        if (reason == "exited-signalled") {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                dead_ = true;
            }
            push(EventKind::Died,
                 signal.empty() ? std::string("process exited on a signal")
                                : "process exited on " + signalText(),
                 deathNote(), crashKindOf(reason, signal));
            return;
        }
        // Any other stop reason is still a death: do not leave the session
        // waiting for an event that will never come.
        {
            std::lock_guard<std::mutex> lock(mutex_);
            dead_ = true;
        }
        push(EventKind::Died, "gdb stop: " + reason, deathNote(), crashKindOf(reason, signal));
    }

    // The one thread that issues -exec-continue. Keeping every resume here
    // means a post-mortem and a breakpoint hit cannot both continue the same
    // inferior (v0.1.2 item 2). It also runs the label's gdb command sequence
    // while the inferior is stopped, so the event carries the command output
    // and the SUT moves only afterwards (v0.1.3 item 2).
    void driveContinues()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!driverStop_) {
            driverCv_.wait(lock, [this] { return driverStop_ || needContinue_; });
            if (driverStop_)
                break;
            needContinue_ = false;
            const std::string breakpointLabel = pendingBreakpointLabel_;
            pendingBreakpointLabel_.clear();
            lock.unlock();
            if (!breakpointLabel.empty())
                handleBreakpoint(breakpointLabel);
            std::string error;
            if (!gdb_.command("-exec-continue", nullptr, &error, 5000)) {
                std::lock_guard<std::mutex> relock(mutex_);
                if (runActive_ && !dead_)
                    fault_ = "cannot continue the SUT: " + error;
            }
            lock.lock();
        }
    }

    // Runs the commands of a label at its breakpoint, then pushes the Observed
    // event with their console output as its note. The inferior stays stopped
    // until the driver resumes it, after this returns.
    void handleBreakpoint(const std::string &label)
    {
        std::string note;
        {
            std::lock_guard<std::mutex> lock(postMortemMutex_);
            const auto it = opt_.commands.find(label);
            if (it != opt_.commands.end()) {
                for (const std::string &cmd : it->second) {
                    std::string result;
                    std::string output;
                    std::string commandError;
                    const bool ok = gdb_.command(cmd, &result, &commandError, 10000, &output);
                    note += output;
                    if (!ok) {
                        if (!note.empty() && note.back() != '\n')
                            note += '\n';
                        note += "gdb-agent: command \"" + cmd + "\" failed: " + commandError + "\n";
                    }
                }
            }
        }
        push(EventKind::Observed, label, note);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stoppedAtBreakpoint_ = false;
        }
    }

    void push(EventKind kind, const std::string &label, const std::string &note = {},
              const std::string &crashKind = {})
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (opt_.debug)
            std::fprintf(stderr, "gdb-agent: push kind=%d label=%s active=%d events=%p t=%lld\n",
                         static_cast<int>(kind), label.c_str(), runActive_ ? 1 : 0,
                         static_cast<void *>(events_), static_cast<long long>(stamp()));
        if (!events_ || (kind != EventKind::Died && !runActive_))
            return;
        events_->push(SutEvent{kind, label, stamp(), note, crashKind});
        lastEvent_ = std::chrono::steady_clock::now();
        quiescentSent_ = false;
    }

    std::int64_t stamp() const
    {
        const auto now = std::chrono::steady_clock::now();
        return std::chrono::duration_cast<std::chrono::milliseconds>(now - start_).count();
    }

    void watchQuiescence()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        while (!workerStop_) {
            // DeepSeek V4.1 Flash: a breakpoint stop is visible work, not SUT
            // silence: never report quiescence while the agent is running the
            // label's commands (v0.1.3 item 2).
            if (events_ && runActive_ && !dead_ && !stoppedAtBreakpoint_ && quiescenceMs_ > 0 &&
                !quiescentSent_) {
                const auto quiet = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - lastEvent_);
                if (quiet.count() >= quiescenceMs_) {
                    quiescentSent_ = true;
                    events_->push(SutEvent{EventKind::Quiescent, "", stamp()});
                }
            }
            workerCv_.wait_for(lock, std::chrono::milliseconds(5));
        }
    }

    std::string formatFrames(const std::string &record) const
    {
        std::string text;
        std::size_t pos = 0;
        while ((pos = record.find("frame={", pos)) != std::string::npos) {
            const std::size_t end = record.find('}', pos);
            if (end == std::string::npos)
                break;
            const std::string frame = record.substr(pos, end - pos + 1);
            const std::string level = miField(frame, "level");
            const std::string func = miField(frame, "func");
            const std::string file = miField(frame, "file");
            const std::string line = miField(frame, "line");
            if (!level.empty()) {
                text += "#" + level + "  " + (func.empty() ? std::string("?") : func);
                if (!file.empty())
                    text += " at " + file + (line.empty() ? std::string() : ":" + line);
                text += "\n";
            }
            pos = end + 1;
        }
        if (text.empty())
            text = "no stack frames were reported\n";
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (dead_ && !fault_.empty())
                text = fault_ + "\n" + text;
        }
        return text;
    }

    std::string corePath()
    {
        if (opt_.dumpDir.empty()) {
            std::error_code ec;
            const std::filesystem::path dir =
                std::filesystem::temp_directory_path(ec) / ("eggembt-gdb-" + std::to_string(::getpid()));
            if (ec)
                return {};
            std::filesystem::create_directories(dir, ec);
            if (ec)
                return {};
            return (dir / ("dump-" + std::to_string(++dumpSerial_) + ".core")).string();
        }
        std::error_code ec;
        std::filesystem::create_directories(opt_.dumpDir, ec);
        if (ec)
            return {};
        return (std::filesystem::path(opt_.dumpDir) / ("dump-" + std::to_string(++dumpSerial_) + ".core"))
            .string();
    }

    Options opt_;
    Pty pty_;
    GdbMi gdb_;
    std::map<std::string, std::string> breakpoints_;  // gdb number -> model label
    std::atomic<bool> outputStop_{false};
    std::thread output_;

    mutable std::mutex mutex_;
    EventQueue *events_ = nullptr;
    std::int64_t quiescenceMs_ = 1000;
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point lastEvent_ = std::chrono::steady_clock::now();
    bool runActive_ = false;
    bool dead_ = false;
    bool quiescentSent_ = false;
    bool workerStop_ = true;
    std::string fault_;
    std::condition_variable workerCv_;
    std::thread worker_;

    // DeepSeek V4.1 Flash: the resume side of a breakpoint stop (v0.1.2 item 2).
    std::condition_variable driverCv_;
    std::thread driver_;
    bool driverStop_ = true;
    bool needContinue_ = false;
    bool stoppedAtBreakpoint_ = false;
    std::string pendingBreakpointLabel_;  // DeepSeek V4.1 Flash: commands still to run
    std::string lastStopReason_;
    std::string lastStopSignal_;

    std::mutex postMortemMutex_;
    int dumpSerial_ = 0;
};

// ---------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------

void usage()
{
    std::cout
        << "Usage: gdb-agent --program FILE [options] [-- PROGRAM_ARGS...]\n"
        << "       gdb-agent --target \"FILE ARGS...\" [options]\n"
        << "\n"
        << "Runs the program under gdb and speaks the eggembt agent protocol on\n"
        << "standard input/output. The model's labels are mapped to gdb breakpoints\n"
        << "and to terminal input lines; no source change is needed.\n"
        << "\n"
        << "  --program FILE       the SUT to debug\n"
        << "  --arg VALUE          one argument for the SUT (repeatable)\n"
        << "  --target \"CMD...\"    program and arguments in one shell-like string\n"
        << "  --observe LABEL=SYMBOL  report a breakpoint hit as an Observed event\n"
        << "                          (repeatable for one label; SYMBOL may be a\n"
        << "                          function, file:line, or *ADDR)\n"
        << "  --command LABEL=GDB-CMD  run GDB-CMD at every breakpoint hit of LABEL and\n"
        << "                          record its output with the event (repeatable;\n"
        << "                          commands run in the order given)\n"
        << "  --input LABEL=TEXT   write TEXT to the SUT's stdin for LABEL (repeatable);\n"
        << "                          without a mapping the label itself is written\n"
        << "  --initial NAME       the model's initial marking this SUT starts in (start)\n"
        << "  --gdb PATH           the debugger to run (gdb)\n"
        << "  --chdir DIR          working directory for the SUT\n"
        << "  --dump-dir DIR       where gcore writes its core files (a temp directory)\n"
        << "  --stdout-events      also report each line the SUT writes to its terminal\n"
        << "  --debug              print the gdb machine-interface traffic to stderr\n"
        << "  -h, --help           this text\n";
}

bool parseOptions(int argc, char **argv, Options &opt, std::string *error)
{
    bool afterDashDash = false;
    std::vector<std::string> rest;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (afterDashDash) {
            rest.push_back(arg);
            continue;
        }
        if (arg == "--") {
            afterDashDash = true;
            continue;
        }
        const auto value = [&](const char *what) -> std::string {
            if (i + 1 >= argc) {
                *error = std::string(what) + " needs a value";
                return {};
            }
            return argv[++i];
        };
        const auto pair = [&](const std::string &text, const char *what) -> std::pair<std::string, std::string> {
            const std::size_t eq = text.find('=');
            if (eq == std::string::npos || eq == 0) {
                *error = std::string(what) + " needs LABEL=VALUE";
                return {};
            }
            return {text.substr(0, eq), text.substr(eq + 1)};
        };

        if (arg == "-h" || arg == "--help") {
            usage();
            std::exit(0);
        } else if (arg == "--program") {
            opt.program = value("--program");
        } else if (arg == "--arg") {
            opt.args.push_back(value("--arg"));
        } else if (arg == "--target") {
            const std::vector<std::string> words = splitCommandLine(value("--target"));
            if (words.empty()) {
                *error = "--target needs a program";
                return false;
            }
            opt.program = words[0];
            opt.args.insert(opt.args.end(), words.begin() + 1, words.end());
        } else if (arg == "--observe") {
            const auto p = pair(value("--observe"), "--observe");
            if (p.first.empty())
                return false;
            if (!validLabel(p.first)) {
                *error = "the label \"" + p.first + "\" contains characters the event marker cannot carry";
                return false;
            }
            if (p.second.empty()) {
                *error = "--observe needs LABEL=LOCATION with a non-empty location";
                return false;
            }
            // DeepSeek V4.1 Flash: repeated --observe for one label are all
            // kept; every location that resolves becomes a breakpoint (v0.1.3
            // item 1.3).
            opt.observe.emplace_back(p.first, p.second);
        } else if (arg == "--command") {
            // DeepSeek V4.1 Flash: a gdb command sequence per label, run at
            // every breakpoint hit (v0.1.3 item 2). The command text may
            // contain '='; only the first one separates the label.
            const auto p = pair(value("--command"), "--command");
            if (p.first.empty())
                return false;
            if (!validLabel(p.first)) {
                *error = "the label \"" + p.first + "\" contains characters the event marker cannot carry";
                return false;
            }
            if (p.second.empty()) {
                *error = "--command needs LABEL=GDB-COMMAND with a non-empty command";
                return false;
            }
            opt.commands[p.first].push_back(p.second);
        } else if (arg == "--input") {
            const auto p = pair(value("--input"), "--input");
            if (p.first.empty())
                return false;
            opt.input[p.first] = decodeEscapes(p.second);
        } else if (arg == "--initial") {
            opt.initial = value("--initial");
        } else if (arg == "--gdb") {
            opt.gdb = value("--gdb");
        } else if (arg == "--chdir") {
            opt.chdir = value("--chdir");
        } else if (arg == "--dump-dir") {
            opt.dumpDir = value("--dump-dir");
        } else if (arg == "--stdout-events") {
            opt.stdoutEvents = true;
        } else if (arg == "--debug") {
            opt.debug = true;
        } else {
            *error = "unknown option \"" + arg + "\" (try --help)";
            return false;
        }
        if (!error->empty())
            return false;
    }
    if (!rest.empty()) {
        if (!opt.program.empty()) {
            *error = "give the program with --program or after --, not both";
            return false;
        }
        opt.program = rest.front();
        opt.args.insert(opt.args.end(), rest.begin() + 1, rest.end());
    }
    if (opt.program.empty()) {
        *error = "no program to debug (--program FILE)";
        return false;
    }
    if (opt.initial.empty()) {
        *error = "--initial needs a non-empty name";
        return false;
    }
    // DeepSeek V4.1 Flash: commands belong to a breakpoint, so their label
    // must name an --observe location (v0.1.3 item 2).
    for (const auto &entry : opt.commands) {
        bool observed = false;
        for (const auto &pair : opt.observe)
            if (pair.first == entry.first) {
                observed = true;
                break;
            }
        if (!observed) {
            *error = "commands were given for \"" + entry.first + "\" but no --observe names that label";
            return false;
        }
    }
    return true;
}

}  // namespace

int main(int argc, char **argv)
{
    Options options;
    std::string error;
    if (!parseOptions(argc, argv, options, &error)) {
        std::fprintf(stderr, "gdb-agent: %s\n", error.c_str());
        return 2;
    }

    GdbAgent agent(options);
    if (!agent.start(&error)) {
        std::fprintf(stderr, "gdb-agent: %s\n", error.c_str());
        return 2;
    }
    std::unique_ptr<ILineTransport> link;
    link = std::make_unique<FdTransport>(0, 1, false);
    AgentServer server(agent, *link, "eggembt-gdb-agent");
    server.start();
    while (!server.waitUntilFinished(std::chrono::milliseconds(200))) {
    }
    return 0;
}

#else

int main()
{
    std::fprintf(stderr, "gdb-agent: this build has no POSIX process support\n");
    return 2;
}

#endif
