// SPDX-License-Identifier: AGPL-3.0-or-later
// The background program as ps4/tests/leave.c loads it: with a simulated Discord, and with everything
// that a long evening leaves behind. LEAVE_SLOW=<ms>: one of its threads does not hear that it has to end.
#include "fake_console.hpp"

extern "C"
{
#include "notify.h"
#include "tls.h"
int resident_main(int argc, char **argv);
int leave_main(int argc, char **argv);
}

std::int64_t hui::sys::monotonic_us()
{
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<std::int64_t>(t.tv_sec) * 1000000 + t.tv_nsec / 1000;
}

static int cleaned; // ours: whoever touches it after we left is caught
static void later() { ++cleaned; }
static void of_a_thread(void *) { ++cleaned; }

static void *evening(void *)
{
    sockaddr_storage to[10];
    socklen_t size[10];
    (void)to, (void)size;
    tls_resolve("localhost", "9", tls_now_ms() + 2000, nullptr, nullptr); // starts a thread that stays
    notify_message("Ana", "hello", nullptr);                             // and this one too
    if (const char *slow = std::getenv("LEAVE_SLOW"))
        usleep(static_cast<useconds_t>(std::atoi(slow)) * 1000);
    ++cleaned;
    return nullptr;
}

int leave_main(int argc, char **argv)
{
    std::snprintf(root, sizeof root, "%s", argv[1]);
    std::fclose(std::fopen(at("phone").c_str(), "w"));
    // What the libraries do: a value of this thread with its destructor, and something for the exit.
    pthread_key_t key;
    pthread_key_create(&key, of_a_thread);
    pthread_setspecific(key, &cleaned);
    std::atexit(later);
    pthread_t t;
    if (pthread_create(&t, nullptr, evening, nullptr) == 0)
        pthread_detach(t);
    return resident_main(argc, argv);
}
