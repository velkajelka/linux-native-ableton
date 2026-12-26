// The desktop's own environment for the programs Live opens links with.
//
// Live opens web pages (Authorize with ableton.com, the manual, Help links) with
// xdg-open. That program, and a browser it starts, inherited Live's environment:
// LD_LIBRARY_PATH with Live's own libraries (FFmpeg 5, ICU 70, Qt 5.15), the
// preloaded AVX-512 emulator and libpathfix.so, QT_PLUGIN_PATH with Live's Qt 5
// plug-ins, QT_QPA_PLATFORM=xcb and the other QT_* settings, LC_ALL/LC_NUMERIC,
// and in a portable folder HOME and XDG_*_HOME pointing into live-home, so a
// browser started there had a new, empty profile (not signed in to ableton.com).
//
// Live itself also changes its environment: it sets XDG_CURRENT_DESKTOP to
// "NoDesktop". Chromium browsers choose the keyring by that name. Started that
// way while no browser window was open, Brave used no keyring: it could not read
// its cookies and deleted them (every login gone), and lost the dark theme.
//
// So a program in kOpeners (or sh -c running one) gets the whole environment Live
// was started with, not Live's own with some variables put back. It is recorded at
// constructor priority 101: before standalone.cpp (102) and before Live's own code.
// Only the launcher ran earlier (tools/launcher.c): LD_PRELOAD and LD_LIBRARY_PATH
// are taken from its LIVE_DESKTOP_* variables, and its own variables are left out.
// The list is built once and never changed, because the exec hooks run in a forked
// child, where nothing may be allocated.
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>
#include <vector>

extern char **environ;
void menufixTrace(const char *fmt, int a = 0, int b = 0, int c = 0);
extern __attribute__((visibility("hidden"))) bool shimActive; // embedded.cpp

namespace {

// The launcher's own variables. LIVE_USER_HOME above all: with it, a launcher started
// from there (a browser opening an ableton: link) takes HOME for switched already and
// leaves a portable live-home.
const char *const kLauncherOnly[] = {"LIVE_USER_HOME", "LIVE_DESKTOP_LD_PRELOAD", "LIVE_DESKTOP_LD_LIBRARY_PATH",
                                     "LIVE_REAL_ROOT", "LIVE_LINK_ROOT", "LIVE_PATHFIX_OLDSTAT"};
const char *const kFromLauncher[] = {"LD_PRELOAD", "LD_LIBRARY_PATH"};
const char *const kOpeners[] = {"xdg-open",   "xdg-email",  "gio",         "kde-open",   "kde-open5",
                                "kde-open6",  "kioclient",  "kioclient5",  "kioclient6", "exo-open",
                                "gnome-open", "gvfs-open",  "x-www-browser", "sensible-browser", "www-browser"};

struct Env {
    std::vector<std::string> strings;
    std::vector<char *> pointers;
};
Env &started()
{
    static Env e;
    return e;
}
bool ready; // set by installDesktopEnv(): in Live, not in its helpers

bool named(const char *entry, const char *name)
{
    const size_t n = strlen(name);
    return !strncmp(entry, name, n) && entry[n] == '=';
}

const char *baseName(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

bool isOpenerName(const char *name, size_t len)
{
    for (const char *o : kOpeners)
        if (strlen(o) == len && !strncmp(name, o, len))
            return true;
    return false;
}

} // namespace

__attribute__((constructor(101))) static void recordDesktopEnv()
{
    std::vector<std::string> &strings = started().strings;
    // A launcher that already switched HOME keeps the user's in LIVE_USER_HOME.
    const char *userHome = getenv("LIVE_USER_HOME");
    for (char **e = environ; e && *e; ++e) {
        bool skip = userHome && named(*e, "HOME");
        for (const char *name : kLauncherOnly)
            skip = skip || named(*e, name);
        for (const char *name : kFromLauncher) // as it is when not started by this launcher
            skip = skip || (named(*e, name) && getenv((std::string("LIVE_DESKTOP_") + name).c_str()));
        if (!skip)
            strings.emplace_back(*e);
    }
    if (userHome)
        strings.push_back(std::string("HOME=") + userHome);
    for (const char *name : kFromLauncher) {
        const char *value = getenv((std::string("LIVE_DESKTOP_") + name).c_str());
        if (value && strcmp(value, "-") != 0) // "-": it was not set
            strings.push_back(std::string(name) + "=" + value);
    }
    for (std::string &s : strings)
        started().pointers.push_back(&s[0]);
    started().pointers.push_back(nullptr);
}

// The environment for path/argv when it is a program that opens links (or
// sh -c running one), else null. Safe in a forked child (no allocation).
char *const *desktopEnvFor(const char *path, char *const argv[])
{
    if (!path)
        return nullptr;
    const char *name = baseName(path);
    bool opener = isOpenerName(name, strlen(name));
    if (!opener && argv && argv[0] && argv[1] && argv[2] && !strcmp(argv[1], "-c")) {
        const char *cmd = argv[2] + strspn(argv[2], " \t");
        const char *end = cmd + strcspn(cmd, " \t");
        const char *word = cmd;
        for (const char *p = cmd; p < end; ++p)
            if (*p == '/')
                word = p + 1;
        opener = isOpenerName(word, size_t(end - word));
    }
    if (!opener)
        return nullptr;
    return ready ? started().pointers.data() : nullptr;
}

// The same for system(): the command line itself.
bool commandIsOpener(const char *command)
{
    if (!command)
        return false;
    const char *cmd = command + strspn(command, " \t");
    const char *end = cmd + strcspn(cmd, " \t");
    const char *word = cmd;
    for (const char *p = cmd; p < end; ++p)
        if (*p == '/')
            word = p + 1;
    return isOpenerName(word, size_t(end - word));
}

// From the shim's start-up (menufix.cpp).
void installDesktopEnv()
{
    if (!shimActive)
        return;
    ready = true;
    menufixTrace("desktopenv: %d variables kept for link openers\n", int(started().strings.size()));
}
