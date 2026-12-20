// Ableton Index's folder watcher: its folder lists kept sorted, removed folders dropped.
// LIVE_INDEX_WATCH=0 turns this off.
//
// The Linux build of Live's file indexer watches folders with inotify from one thread
// (Live 12.4.7 0x20c200). Every 200 ms (its poll timeout) it compares the folders it
// should watch with the ones it watches, both with std::set_difference (0x214040,
// comparator 0x705770, a path compare), and so both lists must be sorted:
//   wanted - watched: added (each with a walk of its folder tree and inotify_add_watch
//     for every folder in it, 0x20d540), and appended to watched (push_back);
//   watched - wanted: their watches removed (0x20d340, inotify_rm_watch).
// Nothing sorts the watched list (a std::vector<std::string> in the watcher object at
// +0x40) and nothing takes a folder out of it. A folder added later that sorts before
// one added earlier made both differences wrong from then on: a set opened after Live
// started, whose project folder (in /home) sorts before the program folder watched
// through the launcher's link (/run/user/<uid>/ableton-live-<hash>, shim/pathfix.c),
// came out as new and as removed on every pass. Its folder tree was walked and watched
// again and its watches removed again five times a second, one more copy of it was
// appended each time, and the indexer's CPU use kept rising (0.5 -> 70 % of a core
// within 5 minutes of opening a set with 20,000 files, with nothing to index). The
// project's own file changes were not seen while its watches were removed. And a
// folder no longer wanted stayed in the list: it was reported removed on every pass
// (a walk over all watches each time), and never watched again when wanted again.
//
// The comparison function gets a wrapper. Before the first comparison of a pass the
// watched list is sorted with Live's comparator and duplicates are dropped (the wanted
// list, the caller's own copy, is sorted too); before the second it is sorted again
// (the first appended the new folders), and after it the folders it reported removed
// are taken out of the list, so after each pass it holds exactly the wanted folders.
// The watcher object is found where the caller keeps it on its stack, and the list is
// changed only when it is the range passed in. Each comparison then sees sorted lists,
// as std::set_difference requires; the walk, the watches and the scans are Live's own.
//
// Known builds (the code is checked byte for byte before anything changes; otherwise
// nothing is hooked):
//   Live 12.4.7:              0x214040 / 0x705770, calls 0x20c2d5 0x20c447, object [rsp+0x10]
//   Live 12.4.16 and 12.4.17: 0x269290 / 0x767b70, calls 0x2613f5 0x261567, object [rsp+0x10]
//   Live 11.3.43:             0x1b1cd0 / 0x738510, calls 0x1a9fba 0x1aa121, object [rsp]
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>

void menufixTrace(const char *fmt, int a = 0, int b = 0, int c = 0); // packmeta-preload.cpp

namespace {

struct Str { // libstdc++ std::string
    char *ptr;
    size_t len;
    union {
        size_t cap;
        char buf[16];
    };
};
struct Vec { // std::vector<std::string>
    Str *begin, *end, *cap;
};

struct Build {
    const char *name;
    uintptr_t diff, compare, call1, call2;
    unsigned objectSlot;          // where the caller keeps the watcher object: [rsp + slot]
    unsigned char prologue[14];   // the diff function's first instructions, moved to the trampoline
    unsigned char compareStart[8]; // the comparator's first bytes
};
const Build kBuilds[] = {
    {"12.4.7", 0x214040, 0x705770, 0x20c2d5, 0x20c447, 0x10,
     {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18},
     {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41}},
    {"12.4.16/12.4.17", 0x269290, 0x767b70, 0x2613f5, 0x261567, 0x10,
     {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x18},
     {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41}},
    {"11.3.43", 0x1b1cd0, 0x738510, 0x1a9fba, 0x1aa121, 0x00,
     {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x28},
     {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53}},
};
constexpr uintptr_t kWatchedList = 0x40; // in the watcher object

using CompareFn = int (*)(const Str *, const Str *);
using DiffFn = void *(*)(Str *, Str *, Str *, Str *, Vec *);
using DeleteFn = void (*)(void *);

const Build *build;
uintptr_t base;
CompareFn compare;
DiffFn original; // trampoline
DeleteFn deleteBuffer;

bool isLocal(const Str *s)
{
    return s->ptr == s->buf;
}

void moveString(Str *to, const Str *from)
{
    const bool local = isLocal(from);
    memcpy(to, from, sizeof *to);
    if (local)
        to->ptr = to->buf;
}

void destroyString(Str *s)
{
    if (!isLocal(s))
        deleteBuffer(s->ptr);
}

// Insertion sort with Live's comparator: the lists hold a few folders and are sorted
// after the first pass, so this is one comparison per element.
void sortRange(Str *first, Str *last)
{
    for (Str *i = first + 1; i < last; i++) {
        if (compare(i, i - 1) >= 0)
            continue;
        Str moving;
        moveString(&moving, i);
        Str *j = i;
        for (; j > first && compare(&moving, j - 1) < 0; j--)
            moveString(j, j - 1);
        moveString(j, &moving);
    }
}

// Sorted, without duplicates.
void sortUnique(Vec *v)
{
    sortRange(v->begin, v->end);
    if (v->begin == v->end)
        return;
    Str *out = v->begin;
    for (Str *i = v->begin + 1; i < v->end; i++) {
        if (compare(out, i) == 0) {
            destroyString(i);
        } else if (++out != i) {
            moveString(out, i);
        }
    }
    v->end = out + 1;
}

// Takes the folders in `removed` (sorted, all in v) out of v.
void eraseRemoved(Vec *v, const Vec *removed)
{
    const Str *r = removed->begin;
    Str *out = v->begin;
    for (Str *i = v->begin; i < v->end; i++) {
        while (r < removed->end && compare(r, i) < 0)
            r++;
        if (r < removed->end && compare(r, i) == 0) {
            destroyString(i);
            r++;
        } else {
            if (out != i)
                moveString(out, i);
            out++;
        }
    }
    v->end = out;
}

} // namespace

// Entered from indexWatchEntry with the caller's stack: stack[0] is the return address.
extern "C" __attribute__((visibility("hidden"), used)) void *indexWatchDiff(Str *first1, Str *last1, Str *first2,
                                                                            Str *last2, Vec *out, uintptr_t *stack)
{
    const uintptr_t from = stack[0] - 5 - base; // the call instruction
    const uintptr_t object = *reinterpret_cast<uintptr_t *>(reinterpret_cast<uintptr_t>(stack + 1) + build->objectSlot);
    Vec *watched = reinterpret_cast<Vec *>(object + kWatchedList);
    if (from == build->call1 && watched->begin == first2 && watched->end == last2) {
        sortRange(first1, last1); // wanted: the caller's copy
        sortUnique(watched);
        return original(first1, last1, watched->begin, watched->end, out);
    }
    if (from == build->call2 && watched->begin == first1 && watched->end == last1) {
        sortUnique(watched); // the first comparison's new folders were appended
        sortRange(first2, last2);
        void *result = original(watched->begin, watched->end, first2, last2, out);
        eraseRemoved(watched, out);
        return result;
    }
    return original(first1, last1, first2, last2, out);
}

// The hook's target: passes the stack pointer (the caller's return address) on in r9.
asm(".text\n"
    ".type indexWatchEntry, @function\n"
    "indexWatchEntry:\n"
    "    mov %rsp, %r9\n"
    "    jmp indexWatchDiff\n"
    ".size indexWatchEntry, .-indexWatchEntry\n");
extern "C" void indexWatchEntry();

namespace {

int firstObject(dl_phdr_info *info, size_t, void *out)
{
    *static_cast<uintptr_t *>(out) = info->dlpi_addr; // the program
    return 1;
}

bool callsDiff(uintptr_t at, uintptr_t diff)
{
    const auto *p = reinterpret_cast<const unsigned char *>(base + at);
    int32_t rel;
    memcpy(&rel, p + 1, 4);
    return p[0] == 0xe8 && base + at + 5 + int64_t(rel) == base + diff;
}

__attribute__((constructor)) void installIndexWatch()
{
    char exe[4096];
    const ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    if (n <= 0)
        return;
    exe[n] = '\0';
    const char *name = strrchr(exe, '/');
    if (!name || strcmp(name + 1, "Ableton Index") != 0)
        return;
    const char *off = getenv("LIVE_INDEX_WATCH");
    if (off && !strcmp(off, "0"))
        return;
    dl_iterate_phdr(firstObject, &base);
    for (const Build &b : kBuilds) {
        const auto *cmp = reinterpret_cast<const unsigned char *>(base + b.compare);
        if (!memcmp(reinterpret_cast<const void *>(base + b.diff), b.prologue, sizeof b.prologue)
            && !memcmp(cmp, b.compareStart, sizeof b.compareStart) && callsDiff(b.call1, b.diff) && callsDiff(b.call2, b.diff)) {
            build = &b;
            break;
        }
    }
    if (!build) {
        menufixTrace("indexwatch: unknown Ableton Index build, not installed\n");
        return;
    }
    deleteBuffer = reinterpret_cast<DeleteFn>(dlsym(RTLD_DEFAULT, "_ZdlPv"));
    if (!deleteBuffer)
        deleteBuffer = free;
    compare = reinterpret_cast<CompareFn>(base + build->compare);

    // Trampoline: the moved instructions (pushes and sub rsp: position independent), then jmp back.
    auto *diff = reinterpret_cast<unsigned char *>(base + build->diff);
    auto *tramp = static_cast<unsigned char *>(
        mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    if (tramp == MAP_FAILED)
        return;
    memcpy(tramp, diff, sizeof build->prologue);
    unsigned char *jmp = tramp + sizeof build->prologue;
    const uintptr_t back = uintptr_t(diff) + sizeof build->prologue;
    jmp[0] = 0xff, jmp[1] = 0x25, memset(jmp + 2, 0, 4), memcpy(jmp + 6, &back, 8); // jmp [rip]
    if (mprotect(tramp, 4096, PROT_READ | PROT_EXEC) != 0)
        return;
    original = reinterpret_cast<DiffFn>(tramp);

    const long page = sysconf(_SC_PAGESIZE);
    const uintptr_t start = uintptr_t(diff) & ~uintptr_t(page - 1);
    const size_t len = uintptr_t(diff) + sizeof build->prologue > start + page ? 2 * page : page;
    if (mprotect(reinterpret_cast<void *>(start), len, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        return;
    unsigned char hook[14] = {0xff, 0x25, 0, 0, 0, 0};
    const uintptr_t to = uintptr_t(&indexWatchEntry);
    memcpy(hook + 6, &to, 8);
    memcpy(diff, hook, sizeof hook);
    mprotect(reinterpret_cast<void *>(start), len, PROT_READ | PROT_EXEC);
    menufixTrace("indexwatch: build %d (kBuilds), folder lists kept sorted\n", int(build - kBuilds));
}

} // namespace
