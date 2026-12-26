// SPDX-License-Identifier: AGPL-3.0-or-later
// Many threads at the same static inside a function: it is made once, and everyone sees it finished.
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <atomic>
#include <thread>
#include <utility>
#include <vector>

static std::atomic<int> made{0}, unfinished{0}, waited{0};
struct Slow {
    int value = 0;
    Slow() { made++, usleep(3000), value = 7; }
};
template <int N> static void meet() {
    static Slow it;
    if (it.value != 7) unfinished++;
}
struct Throws {
    static std::atomic<int> tries;
    Throws() { if (tries++ < 2) throw 1; }
};
std::atomic<int> Throws::tries{0};
static void stubborn() {
    static Throws it;
    waited++;
}
struct Outer { // a static that needs another one
    Outer() { meet<1000>(); }
};
static void nested() { static Outer it; }

template <int... N> static void all(std::integer_sequence<int, N...>) { (meet<N>(), ...); }

int main() {
    std::vector<std::thread> threads;
    for (int i = 0; i < 12; i++)
        threads.emplace_back([] {
            all(std::make_integer_sequence<int, 100>());
            nested();
            for (;;) try { stubborn(); break; } catch (int) {}
        });
    for (auto &t : threads) t.join();
    printf("%s 101 statics, 12 threads: made %d times, seen unfinished %d times\n", made == 101 && !unfinished ? "OK  " : "FAIL", made.load(), unfinished.load());
    printf("%s a constructor that throws twice is tried a third time (%d), and all 12 pass (%d)\n", Throws::tries == 3 && waited == 12 ? "OK  " : "FAIL", Throws::tries.load(), waited.load());
    return made == 101 && !unfinished && Throws::tries == 3 && waited == 12 ? 0 : 1;
}
