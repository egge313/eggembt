// DeepSeek V4.1 Flash: an ordinary, uninstrumented SUT for the gdb agent
// (v0.1.2 item 2). It knows nothing about eggembt, Petri nets, or gdb: it
// reads text lines from standard input and calls its own functions. Build it
// with -O2 -g; the debugger attaches the instrumentation (the breakpoints on
// accept_coin and brew_coffee) from outside.
//
//   coin   insert a coin; the function accept_coin runs
//   brew   brew and serve; the function brew_coffee runs
//   crash  raise SIGSEGV, as a real crash would
//
// The model in examples/gdb/coffee-crash.json names the three inputs and the
// one observable output (coffee.served, tied to brew_coffee by --observe).

#include <csignal>
#include <cstdio>
#include <cstring>

namespace {

volatile int credit = 0;

// noinline keeps the breakpoint target present even at -O2. The debugger, not
// the source, is what observes these functions.
__attribute__((noinline)) void accept_coin()
{
    credit = 1;
    asm volatile("" ::: "memory");
}

__attribute__((noinline)) void brew_coffee()
{
    credit = 0;
    asm volatile("" ::: "memory");
}

__attribute__((noinline)) void explode()
{
    asm volatile("" ::: "memory");
    std::raise(SIGSEGV);
}

}  // namespace

int main()
{
    char line[128];
    while (std::fgets(line, sizeof line, stdin)) {
        line[std::strcspn(line, "\r\n")] = '\0';
        if (std::strcmp(line, "coin") == 0) {
            if (credit == 0)
                accept_coin();
        } else if (std::strcmp(line, "brew") == 0) {
            if (credit == 1)
                brew_coffee();
        } else if (std::strcmp(line, "crash") == 0) {
            explode();
        }
    }
    return 0;
}
