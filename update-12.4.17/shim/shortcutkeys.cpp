// Keys that did not reach Live's own handling (from PR #18, the first part reworked).
//
// Ctrl + a key in Live 12's text fields (LIVE_TEXT_KEYS=0 turns this off).
//
// Live builds its key event (key code, modifiers, UTF-16 character) from Qt's. With
// Ctrl held, Live 12 puts the capital letter into the character as well (it derives the key code
// from it), and its text fields (browser search, renaming) type every character they get,
// control characters too: Ctrl+C typed "C", Ctrl+Z "Z", Ctrl+1 "1", and no shortcut ran. With
// Ctrl held the event now has no character (0, as for the arrow keys); the key code stays.
//
// Tab during a drag (LIVE_DRAG_TAB=0 turns this off): Live's drags are Qt drags
// (QDrag::exec), and while one runs QBasicDrag::eventFilter takes every key, so
// a clip could not be carried from Session to Arrangement view by pressing Tab.
// Qt's xcb plugin calls that filter through its GOT; the wrapper lets Tab pass.
//
// Addresses are file-relative virtual addresses in the Live binary (PIE).
#include "livebuild.h"
#include <QCoreApplication>
#include <QKeyEvent>
#include <QTimer>
#include <cstdint>
#include <dlfcn.h>
#include <link.h>

void menufixTrace(const char *fmt, int a = 0, int b = 0, int c = 0);
void *hookFunction(uintptr_t fn, const unsigned char *prologue, size_t len, void *replacement); // hook.cpp
bool shimPatchGot(const char *library, const char *name, void *replacement);                    // dragcursor.cpp

namespace {

using MakeKeyEvent = char *(*)(char *, QKeyEvent *);
MakeKeyEvent makeKeyEvent;

constexpr unsigned char kPrologue[] = {0x55, 0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x53, 0x48, 0x83, 0xec, 0x10};

uintptr_t mainBase()
{
    uintptr_t b = 0;
    dl_iterate_phdr(
        [](dl_phdr_info *info, size_t, void *out) {
            *static_cast<uintptr_t *>(out) = info->dlpi_addr; // first entry = main program
            return 1;
        },
        &b);
    return b;
}

char *keyEvent(char *out, QKeyEvent *e)
{
    char *event = makeKeyEvent(out, e);
    if (e->modifiers() & Qt::ControlModifier)
        *reinterpret_cast<char16_t *>(event + live12Pick<size_t>(0xc, 0x8)) = 0; // 12.4.16 dropped an int before it
    return event;
}

using DragFilterFn = bool (*)(void *, QObject *, QEvent *);
DragFilterFn realDragFilter;

constexpr char kDragFilterSymbol[] = "_ZN10QBasicDrag11eventFilterEP7QObjectP6QEvent";

bool dragFilter(void *drag, QObject *o, QEvent *e)
{
    if ((e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease || e->type() == QEvent::ShortcutOverride)
        && static_cast<QKeyEvent *>(e)->key() == Qt::Key_Tab)
        return false;
    return realDragFilter(drag, o, e);
}

} // namespace

void installShortcutKeys()
{
    if (live12() && qgetenv("LIVE_TEXT_KEYS") != "0") {
        makeKeyEvent = reinterpret_cast<MakeKeyEvent>(
            hookFunction(mainBase() + live12Pick<uintptr_t>(0x1ff8830, 0x205e5d0), kPrologue, sizeof kPrologue,
                         reinterpret_cast<void *>(&keyEvent)));
        menufixTrace("shortcutkeys: Ctrl + key types nothing %d\n", makeKeyEvent != nullptr);
    }
    if (qgetenv("LIVE_DRAG_TAB") == "0")
        return;
    // After the event loop starts: the xcb plugin is loaded by then.
    QTimer::singleShot(0, [] {
        realDragFilter = reinterpret_cast<DragFilterFn>(dlvsym(RTLD_DEFAULT, kDragFilterSymbol, "Qt_5_PRIVATE_API"));
        const bool hooked = realDragFilter
                            && shimPatchGot("libQt5XcbQpa.so", kDragFilterSymbol, reinterpret_cast<void *>(&dragFilter));
        menufixTrace("shortcutkeys: Tab passes during drags %d\n", hooked);
    });
}
