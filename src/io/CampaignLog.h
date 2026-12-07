// DeepSeek V4.1 Flash: the campaign log (doku section 42).
//
// A second, management-facing log beside the run log. The run log is the
// engine's replayable record of every step; the campaign log is a compact
// JSON-lines diary for a test manager: one header line, one line per finished
// run and one line per campaign, each with the command line, the model's
// specification/SUT versions, a verdict and the coverage reached. The file is
// named by the model's "log_file" key (or --log-file), so a specification can
// keep its own history next to itself.
//
// The format is JSON Lines, like the run log: every line is one complete JSON
// object, appended and flushed as soon as it exists. A crash of the tester
// therefore loses at most the entry in progress, and a text editor can read
// the file line by line. The header makes the format self-describing and
// refuses to append to a file that is not an eggembt campaign log.
//
// A campaign id marks the attempt: every open starts a new id, and every run
// and campaign entry carries it, so a restarted campaign is no longer visible
// only by its run numbers resetting. `campaign-log --campaign N` selects one
// and `--last N` the last few; old entries without an id are assigned one by
// the reader in file order.
#pragma once

#include "engine/Json.h"
#include "engine/Session.h"

#include <fstream>
#include <string>
#include <vector>

namespace pn {

class CampaignLog {
public:
    // Opens (or creates) `path` and writes the header when the file is empty.
    // The command line and notes are repeated in the header and the campaign
    // entry, so a reader does not need the surrounding files to know what ran.
    bool open(const std::string &path, const Net &net, const std::string &commandLine,
              const std::vector<std::string> &notes, std::string *error);

    bool appendRun(const RunReport &run, std::string *error);
    bool appendCampaign(const CampaignReport &campaign, std::string *error);

    void close();
    bool isOpen() const { return file_.is_open(); }

    // The attempt id this open writes into every entry, counting from 1.
    unsigned long long campaign() const { return campaign_; }

    // The manager's word for a run: pass, finding, crash, fail or aborted.
    static const char *runVerdict(RunOutcome outcome);

private:
    bool append(const JsonValue &entry, std::string *error);

    std::ofstream file_;
    unsigned long long campaign_ = 0;
    std::string commandLine_;
    std::vector<std::string> notes_;
    // DeepSeek V4.1 Flash: repeated in every entry, not only in the header, so
    // a line stays meaningful when the file spans several specification or SUT
    // versions.
    std::string specName_;
    std::string specVersion_;
    std::string sutVersion_;
};

// DeepSeek V4.1 Flash: the current UTC time as an ISO-8601 string, e.g.
// "2026-11-26T09:30:00Z". Exposed for tests and for callers that want the same
// stamp in their own output.
std::string campaignLogTime();

// DeepSeek V4.1 Flash: reading a campaign log back (v0.1.7 item 3).  The
// entries stay as JSON values, because no other part of the program needs an
// abstract campaign-log object; the reader only validates the header and
// separates the two entry kinds, so `eggembt campaign-log` can print the
// diary and `jq` and scripts can still work on the untouched file.
struct CampaignLogContents {
    JsonValue header;  // the validated header object
    std::vector<JsonValue> runs;
    std::vector<JsonValue> campaigns;
    std::vector<std::string> warnings;
};

// Reads `path` line by line.  A malformed last line is treated as the
// truncated append of an interrupted writer and reported as a warning, like
// the run-log reader does.  Returns false, with `error`, when the file is not
// an eggembt campaign log or a non-final line is malformed.
bool readCampaignLog(const std::string &path, CampaignLogContents &contents, std::string &error);

}  // namespace pn
