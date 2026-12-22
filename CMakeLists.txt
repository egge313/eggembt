cmake_minimum_required(VERSION 3.16)
project(eggembt LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# DeepSeek V4.1 Flash: the product version lives in src/Version.h, where it follows
# the git branch (doku section 20); the build no longer defines it.

find_package(Threads REQUIRED)

# GLM-5.3-Flash: build with warnings enabled, as journal.md §10 promises for this
# code (the original Qt-based CMakeLists had no warning flags).
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra)
endif()

enable_testing()

# Engine: plain C++17, no Qt, no POSIX beyond a thread. Semantics, reachability
# graph, reverse index, trace tree, coverage database, belief tracker, livelock
# analysis, target phases, suggester, ant colony, asynchronous event queue,
# session, plug-in protocol, run-log replay.
add_library(mbt_engine STATIC
    src/model/Net.h
    src/model/NetBuilder.h
    src/model/Fingerprint.h
    src/model/Fingerprint.cpp
    src/model/NetDiff.h
    src/model/NetDiff.cpp
    src/model/Temporal.h
    src/model/Temporal.cpp
    src/engine/Events.h
    src/engine/Events.cpp
    src/engine/Semantics.h
    src/engine/Semantics.cpp
    src/engine/ReachabilityGraph.h
    src/engine/ReachabilityGraph.cpp
    src/engine/ReverseIndex.h
    src/engine/ReverseIndex.cpp
    src/engine/TraceTree.h
    src/engine/TraceTree.cpp
    src/engine/CoverageDb.h
    src/engine/CoverageDb.cpp
    src/engine/OverlapAnalysis.h
    src/engine/OverlapAnalysis.cpp
    src/engine/BeliefTracker.h
    src/engine/BeliefTracker.cpp
    src/engine/Scc.h
    src/engine/Scc.cpp
    src/engine/LivelockAnalysis.h
    src/engine/LivelockAnalysis.cpp
    src/engine/TargetBoard.h
    src/engine/TargetBoard.cpp
    src/engine/Suggester.h
    src/engine/Suggester.cpp
    src/engine/AntColony.h
    src/engine/AntColony.cpp
    src/engine/EventQueue.h
    src/engine/EventQueue.cpp
    src/engine/SutPlugin.h
    src/engine/Session.h
    src/engine/Session.cpp
    src/engine/TemporalMonitor.h
    src/engine/TemporalMonitor.cpp
    src/engine/Json.h
    src/engine/Json.cpp
    src/engine/Protocol.h
    src/engine/Protocol.cpp
    src/engine/RemotePlugin.h
    src/engine/RemotePlugin.cpp
    src/engine/RunLog.h
    src/engine/RunLog.cpp
)
target_include_directories(mbt_engine PUBLIC src)
target_link_libraries(mbt_engine PUBLIC Threads::Threads)

# I/O at the edge: JSON model loader, PNML model loader (GLM-5.3-Flash,
# doku section 12 item 6) and JSON-lines run log. Pure C++17 as well; the JSON
# it reads and writes is the engine's own (engine/Json.h).
add_library(mbt_core STATIC
    src/io/JsonNetLoader.h
    src/io/JsonNetLoader.cpp
    src/io/PnmlLoader.h
    src/io/PnmlLoader.cpp
    src/io/PnmlWriter.h
    src/io/PnmlWriter.cpp
    src/io/JsonNetWriter.h
    src/io/JsonNetWriter.cpp
    src/io/CampaignLog.h
    src/io/CampaignLog.cpp
    src/io/RunLogIO.h
    src/io/RunLogIO.cpp
    src/io/RunLogUrl.h
    src/io/RunLogUrl.cpp
    src/io/MariaDb.h
    src/io/MariaDb.cpp
)
target_include_directories(mbt_core PUBLIC src)
target_link_libraries(mbt_core PUBLIC mbt_engine)

# The process boundary: stdio/pipe/tcp transports, the generic agent shim and
# the simulated SUT. POSIX-only pieces are compiled where they work; the
# stream transport covers the rest.
add_library(mbt_agent STATIC
    src/engine/AgentServer.h
    src/engine/AgentServer.cpp
    src/engine/SimulatedSut.h
    src/engine/SimulatedSut.cpp
    src/io/Transports.h
    src/io/Transports.cpp
)
target_include_directories(mbt_agent PUBLIC src)
target_link_libraries(mbt_agent PUBLIC mbt_engine)

# The `eggembt` command line tool: check, explore, run, report, agent-sim.
add_executable(eggembt
    src/main.cpp
    src/Version.h
    src/cli/Commands.h
    src/cli/Commands.cpp
    src/cli/Report.h
    src/cli/Report.cpp
    src/cli/Args.h
    src/cli/Console.h
    src/cli/TerminalWidth.h
)
target_link_libraries(eggembt PRIVATE mbt_agent mbt_core)

# GLM-5.3-Flash: the reference agent shim for C++ SUTs (doku section 12,
# item 7): a hand-written SUT wrapped in ISutPlugin + AgentServer, spawned by
# 'eggembt run --agent' in the cli tests.
add_executable(ref-agent examples/agents/ref_agent.cpp)
target_link_libraries(ref-agent PRIVATE mbt_agent)

# DeepSeek V4.1 Flash: the Kimi/Copilot contribution -- a second, larger SUT
# agent for the lock-contention model in contrib/file-server-locks.json. It
# is built and exercised by the cli test, so the contribution is part of the
# standard suite (TODO.md item 3).
add_executable(file-server-agent examples/agents/file-server-agent.cpp)
target_link_libraries(file-server-agent PRIVATE mbt_agent)

# DeepSeek V4.1 Flash: the long-running contribution (TODO.md item 6): a
# 32,252-state pipeline model with two crash gates and one agent whose mode
# fixes either gate. Built and exercised by the cli test.
add_executable(long-running-agent examples/agents/long-running-agent.cpp)
target_link_libraries(long-running-agent PRIVATE mbt_agent)

# DeepSeek V4.1 Flash: the T-suffix contribution (v0.1.7 item 5): the fork
# benchmark of tst_pheromone as a JSON model plus a real agent.  The cli test
# runs it with --tsuffix 0 and --tsuffix 4, so the benefit is visible from the
# shipped example and not only from a unit test.
add_executable(t-suffix-fork-agent contrib/t-suffix-fork-agent.cpp)
target_link_libraries(t-suffix-fork-agent PRIVATE mbt_agent)

# DeepSeek V4.1 Flash: the readers-writers contribution (v0.2.6, TODO.md item
# 11): the same lock-contention idea as the file-server model, in a compact
# six-transition SUT whose agent can run the buggy or the fixed grant rule.
# The cli test runs both modes and checks the error marking.
add_executable(rw-readers-writers-agent contrib/rw-readers-writers-agent.cpp)
target_link_libraries(rw-readers-writers-agent PRIVATE mbt_agent)

# DeepSeek V4.1 Flash: the debugger agent (v0.1.2 item 2). It drives a SUT
# under gdb, using breakpoints as the instrumentation and gdb's signal stop as
# the crash detector. The demo SUT is compiled optimised on purpose: the
# breakpoints, not source annotations, produce the events. The cli test skips
# the scenario when gdb is not installed.
if(UNIX)
    add_executable(gdb-agent examples/agents/gdb_agent.cpp)
    target_link_libraries(gdb-agent PRIVATE mbt_agent)

    add_executable(gdb-demo-sut examples/gdb/coffee-machine.cpp)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(gdb-demo-sut PRIVATE -O2 -g)
    endif()
endif()
find_program(GDB_EXECUTABLE NAMES gdb)

# DeepSeek V4.1 Flash: the MariaDB backend is optional (v0.1.2 item 3). When
# libmariadb is present, `--log mariadb://...` stores the run log in a
# database; otherwise the URL is refused with a clear message and files work
# exactly as before.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(MARIADB QUIET libmariadb)
endif()
if(MARIADB_FOUND)
    target_compile_definitions(mbt_core PRIVATE MBT_HAVE_MARIADB=1)
    target_include_directories(mbt_core PRIVATE ${MARIADB_INCLUDE_DIRS})
    target_link_directories(mbt_core PRIVATE ${MARIADB_LIBRARY_DIRS})
    target_link_libraries(mbt_core PRIVATE ${MARIADB_LIBRARIES})
    target_compile_options(mbt_core PRIVATE ${MARIADB_CFLAGS_OTHER})
    message(STATUS "MariaDB run-log backend: libmariadb found")
else()
    message(STATUS "MariaDB run-log backend: libmariadb not found (files only)")
endif()

# Engine tests (plain C++, no Qt, no network at run time)
foreach(t tst_engine tst_coverage tst_belief tst_livelock tst_suggest tst_ants tst_async tst_overlap tst_crash)
    # DeepSeek V4.1 Flash: tst_pheromone is added below (it needs a plug-in, hence mbt_engine
    # only -- the synchronous benchmark SUT is local to the test, no agent library).
    add_executable(${t} tests/${t}.cpp)
    target_include_directories(${t} PRIVATE tests)
    target_link_libraries(${t} PRIVATE mbt_engine)
    add_test(NAME ${t} COMMAND ${t})
endforeach()

# DeepSeek V4.1 Flash: the pheromone benchmark (doku section 25): a 1000-state
# model with a crashing shortcut at every run's start, run without the colony,
# with the edge pheromone alone, and with the (marking, T-list) pair layer.
add_executable(tst_pheromone tests/tst_pheromone.cpp)
target_include_directories(tst_pheromone PRIVATE tests)
target_link_libraries(tst_pheromone PRIVATE mbt_engine)
add_test(NAME tst_pheromone COMMAND tst_pheromone)

# DeepSeek V4.1 Flash: the run-size benchmark (doku section 32): four
# communicating state machines over a ring of channels, 10,000 states and
# 64,000 edges, run for a fixed wall-clock budget with growing run lengths.
# The default CTest entry is a short structural smoke test; --long runs
# the ten-minute measurement by hand.
add_executable(tst_comm10k tests/tst_comm10k.cpp)
target_include_directories(tst_comm10k PRIVATE tests)
target_link_libraries(tst_comm10k PRIVATE mbt_engine)
add_test(NAME tst_comm10k COMMAND tst_comm10k)

# DeepSeek V4.1 Flash: the reserved lifecycle labels (doku section 26): the
# engine-landed start/restart/resume, the pause/down gate, and the campaign
# that presses the model's own start before it tests anything.
add_executable(tst_lifecycle tests/tst_lifecycle.cpp)
target_include_directories(tst_lifecycle PRIVATE tests)
target_link_libraries(tst_lifecycle PRIVATE mbt_agent)  # the campaign test drives SimulatedSut
add_test(NAME tst_lifecycle COMMAND tst_lifecycle)

# Session and remote tests drive the simulated SUT plug-in.
foreach(t tst_session tst_remote)
    add_executable(${t} tests/${t}.cpp)
    target_include_directories(${t} PRIVATE tests)
    target_link_libraries(${t} PRIVATE mbt_agent)
    add_test(NAME ${t} COMMAND ${t})
endforeach()

# Transports, agent shim and simulated SUT: stdio, pipes, child processes, TCP.
add_executable(tst_transports tests/tst_transports.cpp)
target_include_directories(tst_transports PRIVATE tests)
target_link_libraries(tst_transports PRIVATE mbt_agent)
add_test(NAME tst_transports COMMAND tst_transports)

# JSON model loader (checked against the examples) and run-log I/O.
add_executable(tst_jsonnetloader tests/tst_jsonnetloader.cpp)
target_include_directories(tst_jsonnetloader PRIVATE tests)
target_link_libraries(tst_jsonnetloader PRIVATE mbt_core)
target_compile_definitions(tst_jsonnetloader PRIVATE
    EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples")
add_test(NAME tst_jsonnetloader COMMAND tst_jsonnetloader)

add_executable(tst_runlogio tests/tst_runlogio.cpp)
target_include_directories(tst_runlogio PRIVATE tests)
target_link_libraries(tst_runlogio PRIVATE mbt_core)
add_test(NAME tst_runlogio COMMAND tst_runlogio)

# DeepSeek V4.1 Flash: temporal properties (v0.3.7, TODO.md item T17): the
# LTLf parser, canonical printer, three-valued evaluator, the run-time
# monitor, and the Session's bonus/violation/unfinished behaviour against the
# simulated SUT.
add_executable(tst_temporal tests/tst_temporal.cpp)
target_include_directories(tst_temporal PRIVATE tests)
target_link_libraries(tst_temporal PRIVATE mbt_agent)
add_test(NAME tst_temporal COMMAND tst_temporal)

# DeepSeek V4.1 Flash: the specification comparison (doku section 43).
add_executable(tst_netdiff tests/tst_netdiff.cpp)
target_include_directories(tst_netdiff PRIVATE tests)
target_link_libraries(tst_netdiff PRIVATE mbt_core)
add_test(NAME tst_netdiff COMMAND tst_netdiff)

# GLM-5.3-Flash: PNML import (doku section 12, item 6), checked against the
# shipped example; the session part uses the simulated SUT plug-in.
add_executable(tst_pnml tests/tst_pnml.cpp)
target_include_directories(tst_pnml PRIVATE tests)
target_link_libraries(tst_pnml PRIVATE mbt_core mbt_agent)
target_compile_definitions(tst_pnml PRIVATE
    EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/examples")
add_test(NAME tst_pnml COMMAND tst_pnml)

# DeepSeek V4.1 Flash: installing the programs (INSTALL.md). The product is the
# command-line tool; ref-agent is the reference agent shim, useful to check a
# fresh install against a SUT without writing one. On POSIX, gdb-agent is
# installed too (v0.1.2 item 2): it is a working agent, not just a demo. The
# internal static libraries are not installed -- nothing outside links against
# them.
include(GNUInstallDirs)
install(TARGETS eggembt ref-agent RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(TARGET gdb-agent)
    install(TARGETS gdb-agent RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

# End-to-end tests of the tool: real processes, pipes and sockets.
set(EGGEMBT_CLI_ENV
    "EGGEMBT=$<TARGET_FILE:eggembt>"
    "EXAMPLES=${CMAKE_CURRENT_SOURCE_DIR}/examples"
    "REF_AGENT=$<TARGET_FILE:ref-agent>"
    "FILE_SERVER_AGENT=$<TARGET_FILE:file-server-agent>"
    "LONG_RUNNING_AGENT=$<TARGET_FILE:long-running-agent>"
    "T_SUFFIX_FORK_AGENT=$<TARGET_FILE:t-suffix-fork-agent>"
    "RW_READERS_WRITERS_AGENT=$<TARGET_FILE:rw-readers-writers-agent>")
if(TARGET gdb-agent)
    list(APPEND EGGEMBT_CLI_ENV
        "GDB_AGENT=$<TARGET_FILE:gdb-agent>"
        "GDB_DEMO_SUT=$<TARGET_FILE:gdb-demo-sut>"
        "GDB_EXECUTABLE=${GDB_EXECUTABLE}")
endif()
add_test(NAME cli_test
    COMMAND ${CMAKE_COMMAND} -E env ${EGGEMBT_CLI_ENV}
        sh ${CMAKE_CURRENT_SOURCE_DIR}/cli_test.sh)

# DeepSeek V4.1 Flash: the publication build check (v0.2.9, TODO.md item 11).
# The script builds the paper in a temporary directory, checks that the PDF
# names the version in src/Version.h, and fails on an overfull box. A machine
# without TeX Live skips it with exit code 77, like the MariaDB and gdb tests.
add_test(NAME publication_build
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/publication/build.sh --check)
set_tests_properties(publication_build PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)

# DeepSeek V4.1 Flash: the MariaDB backend test starts a private server in a
# temporary directory (v0.1.2 item 3). It is registered only when the client
# library and the server tools are all present, so a normal build without a
# database server runs the file tests unchanged.
find_program(MARIADB_SERVER NAMES mariadbd)
find_program(MARIADB_INSTALL_DB NAMES mariadb-install-db)
find_program(MARIADB_CLIENT NAMES mariadb)
if(MARIADB_FOUND AND MARIADB_SERVER AND MARIADB_INSTALL_DB AND MARIADB_CLIENT)
    add_test(NAME mariadb_backend
        COMMAND ${CMAKE_COMMAND} -E env
            "EGGEMBT=$<TARGET_FILE:eggembt>"
            "EXAMPLES=${CMAKE_CURRENT_SOURCE_DIR}/examples"
            "MARIADBD=${MARIADB_SERVER}"
            "MARIADB_INSTALL_DB=${MARIADB_INSTALL_DB}"
            "MARIADB_CLIENT=${MARIADB_CLIENT}"
            sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/mariadb_test.sh)
    set_tests_properties(mariadb_backend PROPERTIES TIMEOUT 180)
else()
    message(STATUS "MariaDB backend test: server tools not found (skipped)")
endif()
