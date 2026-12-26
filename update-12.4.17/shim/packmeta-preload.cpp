// libpackmeta.so: the pack metadata fix (packmeta.cpp) and the file indexer's folder-watch fix
// (indexwatch.cpp) as a preload library of its own, libc only, so that the programs Live starts
// get it too. Live does not read a pack's Metadata.cfg
// itself: its file indexer (Ableton Index) does, and Live's helpers run without libmenufix.so
// (menufix.cpp keeps only the emulator, libpathfix.so and this library in their preload).
// The launcher preloads it after libmenufix.so; the shim's fopen (licensing.cpp) reaches this
// one through RTLD_NEXT.
// MENUFIX_PACK_META=0 turns it off.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <sys/syscall.h>
#include <unistd.h>

void *nextSymbol(const char *name, const char *version)
{
    return dlvsym(RTLD_NEXT, name, version);
}

// MENUFIX_DEBUG=<file>: the same trace file as the shim's, each line with its process.
void menufixTrace(const char *fmt, int a, int b, int c)
{
    const char *path = getenv("MENUFIX_DEBUG");
    if (!path)
        return;
    static const auto real = reinterpret_cast<FILE *(*)(const char *, const char *)>(nextSymbol("fopen", "GLIBC_2.2.5"));
    if (FILE *f = real(path, "ae")) {
        fprintf(f, "[pid %d] ", int(getpid()));
        fprintf(f, fmt, a, b, c);
        fclose(f);
    }
}

using FopenFn = FILE *(*)(const char *, const char *);
FILE *packMetaFopen(FopenFn real, const char *path, const char *mode); // packmeta.cpp

extern "C" FILE *fopen(const char *path, const char *mode)
{
    static const auto real = reinterpret_cast<FopenFn>(nextSymbol("fopen", "GLIBC_2.2.5"));
    return packMetaFopen(real, path, mode);
}

// Live's plug-in scanner outlives a crashed Live: it waits for an answer without a time limit
// and has SIGTERM blocked (issue #19). In the scanner only, a thread waits for the end of Live
// and ends the scanner. Which process is Live comes from the shim (MENUFIX_LIVE_PID,
// standalone.cpp): when Live crashes while the scanner is still being loaded, the parent process
// is another one by the time this runs. No PR_SET_PDEATHSIG: that fires when the thread that
// started the scanner ends, also while Live runs. MENUFIX_SCANNER_EXIT=0 turns it off.
static void *endWithLive(void *arg)
{
    const pid_t live = pid_t(reinterpret_cast<long>(arg));
    const bool child = getppid() == live;
    pollfd p = {int(syscall(SYS_pidfd_open, live, 0)), POLLIN, 0}; // Linux 5.3
    int ended = 0;
    while (p.fd >= 0 && (ended = poll(&p, 1, -1)) < 0 && errno == EINTR) {
    }
    if (ended < 1) // no pidfd, or no such process any more: look once a second
        while ((kill(live, 0) == 0 || errno != ESRCH) && (!child || getppid() == live))
            sleep(1);
    menufixTrace("scanner: Live is gone, ending\n", 0, 0, 0);
    _exit(0);
}

__attribute__((constructor)) static void watchLive()
{
    const char *off = getenv("MENUFIX_SCANNER_EXIT");
    if (strcmp(program_invocation_short_name, "Ableton Plugin Scanner") || (off && !strcmp(off, "0")))
        return;
    // By name: glibc before 2.34 has it in libpthread, with another version.
    static const auto create = reinterpret_cast<decltype(&pthread_create)>(dlsym(RTLD_DEFAULT, "pthread_create"));
    if (!create)
        return;
    sigset_t all, old;
    sigfillset(&all);
    sigprocmask(SIG_SETMASK, &all, &old); // the scanner's signals stay with its own threads
    const char *pid = getenv("MENUFIX_LIVE_PID");
    const long live = pid ? atol(pid) : 0;
    pthread_t thread;
    if (!create(&thread, nullptr, endWithLive, reinterpret_cast<void *>(live > 1 ? live : long(getppid()))))
        pthread_detach(thread);
    sigprocmask(SIG_SETMASK, &old, nullptr);
}
