// eggembt: model-based testing with Petri-net specifications.
#include "Version.h"  // DeepSeek V4.1 Flash: the version lives in one place
#include "cli/Commands.h"
#include "cli/TerminalWidth.h"  // DeepSeek V4.1 Flash: 79-column terminal output

#include <exception>
#include <iostream>
#include <string>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace {

bool optionGiven(const std::vector<std::string> &args, const std::string &name)
{
    for (const std::string &arg : args)
        if (arg == name || arg.rfind(name + "=", 0) == 0)
            return true;
    return false;
}

}  // namespace

int main(int argc, char **argv)
{
    std::vector<std::string> args(argv + 1, argv + argc);

    // DeepSeek V4.1 Flash: every human line that reaches a terminal is folded
    // at 79 columns (v0.1.4 item 9).  Documents written by export/import and
    // the plug-in protocol on standard output stay byte-for-byte untouched.
    bool stdoutTerminal = false;
    bool stderrTerminal = false;
#if defined(__unix__) || defined(__APPLE__)
    stdoutTerminal = ::isatty(STDOUT_FILENO) != 0;
    stderrTerminal = ::isatty(STDERR_FILENO) != 0;
#endif
    bool machineStdout = false;
    if (!args.empty()) {
        const std::string &command = args[0];
        if (command == "agent-sim")
            machineStdout = true;
        else if ((command == "run" || command == "campaign") && optionGiven(args, "--stdio"))
            machineStdout = true;
        else if ((command == "export" || command == "import") && !optionGiven(args, "--output"))
            machineStdout = true;
    }
    cli::TerminalWidthGuard stdoutWidth(std::cout, stdoutTerminal && !machineStdout);
    cli::TerminalWidthGuard stderrWidth(std::cerr, stderrTerminal);

    if (args.empty()) {
        cli::printUsage(std::cerr);
        return cli::kExitUsage;
    }

    const std::string command = args.front();
    args.erase(args.begin());

    try {
        if (command == "help" || command == "--help" || command == "-h") {
            if (!args.empty() && args[0] != "help") {
                args.push_back("--help");
                const std::string target = args[0];
                args.clear();
                args.push_back("--help");
                if (target == "check") return cli::cmdCheck(args, std::cout, std::cerr);
                if (target == "explore") return cli::cmdExplore(args, std::cout, std::cerr);
                if (target == "run") return cli::cmdRun(args, std::cout, std::cerr);
                if (target == "campaign") return cli::cmdCampaign(args, std::cout, std::cerr);
                if (target == "report") return cli::cmdReport(args, std::cout, std::cerr);
                if (target == "logs") return cli::cmdLogs(args, std::cout, std::cerr);  // DeepSeek V4.1 Flash
                if (target == "campaign-log") return cli::cmdCampaignLog(args, std::cout, std::cerr);
                if (target == "diff") return cli::cmdDiff(args, std::cout, std::cerr);  // DeepSeek V4.1 Flash
                if (target == "compare") return cli::cmdCompare(args, std::cout, std::cerr);
                if (target == "export") return cli::cmdExport(args, std::cout, std::cerr);  // DeepSeek V4.1 Flash
                if (target == "import") return cli::cmdImport(args, std::cout, std::cerr);  // DeepSeek V4.1 Flash
                if (target == "agent-sim") return cli::cmdAgentSim(args, std::cout, std::cerr);
            }
            cli::printUsage(std::cout);
            return cli::kExitOk;
        }
        if (command == "version" || command == "--version") {
            std::cout << "eggembt " << EGGEMBT_VERSION << "\n";
            return cli::kExitOk;
        }
        // GLM-5.3-Flash: the tool's credits, exactly as Egge asked for them
        // (the indented lines start with four spaces, byte for byte, and each
        // artificial author is credited on a line of its own).
        if (command == "credits" || command == "--credits") {
            std::cout << "Egge's Model-Based Tester\n"
                         "    Designer: Esa Kettunen\n"
                         "    Copyright (c) Esa Kettunen 2026\n"
                         "    Software written by artificial intelligence: Claude Sonnet 5.5 Medium\n"
                         "    Software written by artificial intelligence: GLM-5.3-Flash\n"
                         // DeepSeek V4.1 Flash: Egge's batch-20 credit line.
                         "    Software written by artificial intelligence: DeepSeek V4.1 Flash\n"
                         "    Test specifications written by artificial intelligence: Kimi\n"
                         "    Tests written by artificial intelligence: Copilot\n"
                         "    Some documentation written by artificial intelligence: Google Gemini\n";
            return cli::kExitOk;
        }
        if (command == "check") return cli::cmdCheck(args, std::cout, std::cerr);
        if (command == "explore") return cli::cmdExplore(args, std::cout, std::cerr);
        if (command == "run") return cli::cmdRun(args, std::cout, std::cerr);
        if (command == "campaign") return cli::cmdCampaign(args, std::cout, std::cerr);
        if (command == "report") return cli::cmdReport(args, std::cout, std::cerr);
        if (command == "logs") return cli::cmdLogs(args, std::cout, std::cerr);  // DeepSeek V4.1 Flash
        if (command == "campaign-log") return cli::cmdCampaignLog(args, std::cout, std::cerr);
        if (command == "diff") return cli::cmdDiff(args, std::cout, std::cerr);  // DeepSeek V4.1 Flash
        if (command == "compare") return cli::cmdCompare(args, std::cout, std::cerr);
        if (command == "export") return cli::cmdExport(args, std::cout, std::cerr);  // DeepSeek V4.1 Flash
        if (command == "import") return cli::cmdImport(args, std::cout, std::cerr);  // DeepSeek V4.1 Flash
        if (command == "agent-sim") return cli::cmdAgentSim(args, std::cout, std::cerr);
    } catch (const std::exception &e) {
        std::cerr << "eggembt: internal error: " << e.what() << "\n";
        return cli::kExitInfra;
    }
    std::cerr << "eggembt: unknown command \"" << command << "\"\n\n";
    cli::printUsage(std::cerr);
    return cli::kExitUsage;
}
