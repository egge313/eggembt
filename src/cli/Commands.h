// The commands of the `eggembt` tool. Each takes its arguments (without the command
// name) and the streams to write to, and returns the process exit code.
#pragma once

#include <iosfwd>
#include <string>
#include <vector>

namespace cli {

constexpr int kExitOk = 0;
constexpr int kExitFailures = 1;    // the SUT misbehaved: deviation, deadlock or livelock found
constexpr int kExitUsage = 2;       // bad command line, bad model, bad log
constexpr int kExitInfra = 3;       // the agent or the connection did not work
constexpr int kExitIncomplete = 4;  // --require-complete and coverage is not complete

void printUsage(std::ostream &out);

int cmdCheck(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);
int cmdExplore(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);
int cmdRun(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);
// DeepSeek V4.1 Flash: `run` is one run, `campaign` repeats until covered or
// a limit stops it (v0.1.4 item 3).
int cmdCampaign(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);
int cmdReport(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);
int cmdAgentSim(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);

// DeepSeek V4.1 Flash: compare two specification versions and report what
// changed, without running anything (doku section 43).
int cmdDiff(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);

// GLM-5.3-Flash: mutual overlap of the coverage of two run logs (campaigns),
// e.g. recorded with the same seed and with a different one.
int cmdCompare(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);

// DeepSeek V4.1 Flash: convert a model to standard PNML (doku section 27),
// with the eggembt-only annotations kept as comments and one toolspecific block.
int cmdExport(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);

// DeepSeek V4.1 Flash: convert a model (PNML or JSON) to the eggembt JSON
// format, so a PNML net can be annotated for testing (doku section 40).
int cmdImport(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);

// DeepSeek V4.1 Flash: database maintenance without the SQL client (v0.1.3
// item 1.2): list the named run logs, or delete one named in the URL.
int cmdLogs(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);

// DeepSeek V4.1 Flash: read back the management-facing campaign log that
// --log-file writes (v0.1.7 item 3).
int cmdCampaignLog(const std::vector<std::string> &args, std::ostream &out, std::ostream &err);

}  // namespace cli
