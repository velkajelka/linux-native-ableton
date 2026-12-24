// Keys that did not reach Live's own handling.
//
// Ctrl+C, Ctrl+V and Ctrl+X in text fields (LIVE_CLIPBOARD_KEYS=0 turns this
// off): Live turns Ctrl + a letter into that capital letter plus the modifier,
// and its text fields (browser search, renaming a track) take the letter as
// typed text before the key gets to the menu shortcuts. So Ctrl+C typed "C",
// while Edit > Copy worked, as does Ctrl+A, which the fields handle themselves.
// The three keys now run the menu command that has that shortcut, through the
// same entry point as the menu bar (nativemenu.cpp). Outside text fields that
// is what the shortcut does anyway. A command that is not enabled (copy with
// nothing selected) does nothing, as on Windows. Live 12 only.
//
// Tab during a drag (LIVE_DRAG_TAB=0 turns this off): Live's drags are Qt drags
// (QDrag::exec), and while one runs QBasicDrag::eventFilter takes every key, so
// a clip could not be carried from Session to Arrangement view by pressing Tab.
// Qt's xcb plugin calls that filter through its GOT; the wrapper lets Tab pass.
#include <QApplication>
#include <QKeyEvent>
#include <QTimer>
#include <QWidget>
#include <dlfcn.h>

void menufixTrace(const char *fmt, int a = 0, int b = 0, int c = 0);
bool shimPatchGot(const char *library, const char *name, void *replacement); // dragcursor.cpp
bool liveMenuShortcut(char letter);                                          // nativemenu.cpp

namespace {

class ClipboardKeys : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject *o, QEvent *e) override
    {
        if (e->type() != QEvent::KeyPress || !o->isWidgetType())
            return false;
        const auto *key = static_cast<QKeyEvent *>(e);
        if ((key->key() != Qt::Key_C && key->key() != Qt::Key_V && key->key() != Qt::Key_X)
            || key->modifiers() != Qt::ControlModifier)
            return false;
        // Live's main windows only: not dialogs, and not while a menu is open.
        if (!static_cast<QWidget *>(o)->window()->inherits("QMainWindow") || QApplication::activePopupWidget()
            || QApplication::activeModalWidget())
            return false;
        return liveMenuShortcut(char(key->key()));
    }
};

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
    // After the event loop starts: the xcb plugin is loaded by then, and a
    // filter installed last sees the keys first.
    QTimer::singleShot(0, [] {
        if (qgetenv("LIVE_CLIPBOARD_KEYS") != "0")
            qApp->installEventFilter(new ClipboardKeys(qApp));
        if (qgetenv("LIVE_DRAG_TAB") == "0")
            return;
        realDragFilter = reinterpret_cast<DragFilterFn>(dlvsym(RTLD_DEFAULT, kDragFilterSymbol, "Qt_5_PRIVATE_API"));
        menufixTrace(realDragFilter
                             && shimPatchGot("libQt5XcbQpa.so", kDragFilterSymbol, reinterpret_cast<void *>(&dragFilter))
                         ? "shortcutkeys: Tab passes during drags\n"
                         : "shortcutkeys: drag filter not hooked\n");
    });
}
