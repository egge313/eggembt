// DeepSeek V4.1 Flash: a terminal-width guard for ordinary command output
// (v0.1.4 item 9).  Help has its own reflowing wrapper in Commands.cpp; this
// one is for reports, progress lines and diagnostics.  It folds a physical
// line that is wider than 79 columns and leaves shorter lines alone, so a
// table row or a heading never absorbs the line below it.
#pragma once

#include <algorithm>
#include <cstddef>
#include <ostream>
#include <streambuf>
#include <string>
#include <vector>

namespace cli {

class HardWrapBuffer : public std::streambuf {
public:
    explicit HardWrapBuffer(std::streambuf *dest, std::size_t width = 79)
        : dest_(dest), width_(width)
    {
    }

    ~HardWrapBuffer() override { emitPending(); }

    // Writes a partial line, if any, without adding a newline.  Called by the
    // guard's destructor before the stream is restored.
    void emitPending()
    {
        if (!line_.empty()) {
            emitLine(line_);
            line_.clear();
        }
    }

    static std::size_t visibleWidth(const std::string &text)
    {
        std::size_t width = 0;
        for (std::size_t i = 0; i < text.size();) {
            const unsigned char c = static_cast<unsigned char>(text[i]);
            if (c == 0x1b && i + 1 < text.size() && text[i + 1] == '[') {
                i += 2;
                while (i < text.size()) {
                    const unsigned char end = static_cast<unsigned char>(text[i++]);
                    if (end >= 0x40 && end <= 0x7e)
                        break;
                }
                continue;
            }
            if ((c & 0xc0) != 0x80)
                ++width;
            ++i;
        }
        return width;
    }

protected:
    int_type overflow(int_type ch) override
    {
        if (traits_type::eq_int_type(ch, traits_type::eof()))
            return traits_type::not_eof(ch);
        const char c = traits_type::to_char_type(ch);
        if (c == '\n') {
            emitLine(line_);
            line_.clear();
            dest_->sputc('\n');
        } else {
            line_ += c;
        }
        return ch;
    }

    std::streamsize xsputn(const char *s, std::streamsize n) override
    {
        for (std::streamsize i = 0; i < n; ++i)
            overflow(traits_type::to_int_type(s[i]));
        return n;
    }

    // Complete lines are emitted as soon as their newline arrives.  A partial
    // line is held until the next newline or the guard's destruction; this is
    // what keeps std::cerr's unit-buffer flushes from breaking a line apart
    // before it can be wrapped.
    int sync() override { return 0; }

private:
    static std::size_t indentOf(const std::string &line)
    {
        return line.find_first_not_of(' ');
    }

    static std::size_t ansiEnd(const std::string &line, std::size_t start)
    {
        std::size_t i = start + 1;
        if (i >= line.size() || line[i] != '[')
            return start + 1;
        ++i;
        while (i < line.size()) {
            const unsigned char c = static_cast<unsigned char>(line[i++]);
            if (c >= 0x40 && c <= 0x7e)
                return i;
        }
        return line.size();
    }

    // The last byte at or before `limit` that can end a chunk without cutting
    // a UTF-8 code point or an ANSI escape sequence in half.
    static std::size_t safeBreak(const std::string &line, std::size_t pos, std::size_t limit)
    {
        if (limit >= line.size())
            return line.size();
        std::size_t br = line.rfind(' ', limit);
        if (br == std::string::npos || br <= pos)
            br = limit;
        const std::size_t esc = line.rfind('\x1b', br);
        if (esc != std::string::npos && esc >= pos && ansiEnd(line, esc) > br)
            br = esc;
        while (br > pos && (static_cast<unsigned char>(line[br]) & 0xc0) == 0x80)
            --br;
        return br > pos ? br : std::min(limit, line.size());
    }

    void emitLine(const std::string &line)
    {
        if (line.empty())
            return;
        if (visibleWidth(line) <= width_) {
            dest_->sputn(line.data(), static_cast<std::streamsize>(line.size()));
            return;
        }

        const std::size_t indent = indentOf(line);
        const std::size_t hang =
            indent == std::string::npos ? 2 : std::min<std::size_t>(indent + 2, 18);
        const std::size_t continuation = (hang == 0 ? 2 : hang);
        std::vector<std::string> chunks;
        std::size_t pos = 0;
        bool first = true;
        while (pos < line.size()) {
            const std::size_t avail = first ? width_ : (width_ > continuation ? width_ - continuation : width_);
            if (visibleWidth(line.substr(pos)) <= avail) {
                std::string chunk;
                if (!first)
                    chunk.assign(continuation, ' ');
                chunk += line.substr(pos);
                chunks.push_back(std::move(chunk));
                break;
            }
            std::size_t br = safeBreak(line, pos, pos + avail);
            if (br <= pos)
                br = std::min(pos + avail, line.size());
            std::string chunk;
            if (!first)
                chunk.assign(continuation, ' ');
            chunk += line.substr(pos, br - pos);
            chunks.push_back(std::move(chunk));
            pos = br;
            while (pos < line.size() && line[pos] == ' ')
                ++pos;
            first = false;
        }
        for (std::size_t i = 0; i < chunks.size(); ++i) {
            if (i != 0)
                dest_->sputc('\n');
            dest_->sputn(chunks[i].data(), static_cast<std::streamsize>(chunks[i].size()));
        }
    }

    std::streambuf *dest_;
    std::size_t width_;
    std::string line_;
};

// Installs a HardWrapBuffer on one stream while it is alive.  The caller
// decides whether the stream is a terminal and whether its output is meant
// for humans; machine-readable documents and the plug-in protocol must not be
// folded.
class TerminalWidthGuard {
public:
    TerminalWidthGuard(std::ostream &out, bool enabled)
        : out_(out), old_(out.rdbuf()), buffer_(old_), enabled_(enabled)
    {
        if (enabled_)
            out_.rdbuf(&buffer_);
    }

    ~TerminalWidthGuard()
    {
        if (!enabled_)
            return;
        buffer_.emitPending();
        out_.rdbuf(old_);
    }

    TerminalWidthGuard(const TerminalWidthGuard &) = delete;
    TerminalWidthGuard &operator=(const TerminalWidthGuard &) = delete;

private:
    std::ostream &out_;
    std::streambuf *old_;
    HardWrapBuffer buffer_;
    bool enabled_;
};

}  // namespace cli
