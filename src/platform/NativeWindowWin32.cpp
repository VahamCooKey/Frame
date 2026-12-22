// Windows-only implementation of INativeWindow. The whole file may assume
// Win32; project lint forbids _WIN32 ifdefs anywhere outside src/platform/.
//
// Keep the Win32 SDK headers ahead of any Qt include and define NOMINMAX so
// the min/max macros cannot collide with Qt/std headers pulled in below.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <shobjidl.h>
// SHAppBarMessage: auto-hide taskbar edges for the maximized placement.
#include <shellapi.h>
// GET_X_LPARAM/GET_Y_LPARAM for the WM_NCHITTEST border hit-test below.
#include <windowsx.h>

// Older SDKs do not declare these; values per Microsoft docs.
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_TRANSITIONS_FORCEDISABLED
#define DWMWA_TRANSITIONS_FORCEDISABLED 3
#endif

#include "NativeWindowWin32.h"
#include "WindowFrameMath.h"

#include <QCollator>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLocale>
#include <QProcess>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopedValueRollback>
#include <QTimer>

#include <algorithm>

namespace {
thread_local IFileDialog *activeFileDialog = nullptr;

HRESULT showFileDialog(IFileDialog *dialog, HWND owner)
{
    QScopedValueRollback<IFileDialog *> current(activeFileDialog, dialog);
    return dialog->Show(owner);
}

// Plain 1px-tall black window that covers the row the main window leaves
// uncovered in fullscreen. It presents no swapchain of its own, so it is
// irrelevant to the NVIDIA full-screen classification; it just paints the
// seam solid black instead of showing the desktop.
constexpr wchar_t kEdgeCoverClassName[] = L"FrameEdgeCover";

ATOM ensureEdgeCoverClass()
{
    static const ATOM atom = [] {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = CreateSolidBrush(RGB(0, 0, 0));
        wc.lpszClassName = kEdgeCoverClassName;
        return RegisterClassExW(&wc);
    }();
    return atom;
}

QString pathOfShellItem(IShellItem *item)
{
    if (!item)
        return {};
    QString path;
    PWSTR filePath = nullptr;
    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &filePath))) {
        path = QString::fromWCharArray(filePath);
        CoTaskMemFree(filePath);
    }
    return path;
}

// F10: one dialog routine for both the single- and multi-select callers.
// With allowMultiple the returned list can hold more than one entry; the
// single-select wrappers just take the first.
QStringList openFileDialog(HWND owner, const wchar_t *title,
                           const COMDLG_FILTERSPEC *filters, UINT filterCount,
                           bool allowMultiple)
{
    const HRESULT initResult = CoInitializeEx(
        nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(initResult) && initResult != RPC_E_CHANGED_MODE)
        return {};

    const bool uninitialize = SUCCEEDED(initResult);
    IFileOpenDialog *dialog = nullptr;
    const HRESULT createResult = CoCreateInstance(
        CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&dialog));
    if (FAILED(createResult)) {
        if (uninitialize)
            CoUninitialize();
        return {};
    }

    FILEOPENDIALOGOPTIONS options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        options |= FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST
                   | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR;
        if (allowMultiple)
            options |= FOS_ALLOWMULTISELECT;
        dialog->SetOptions(options);
    }
    dialog->SetTitle(title);
    dialog->SetFileTypes(filterCount, filters);
    dialog->SetFileTypeIndex(1);

    QStringList paths;
    if (SUCCEEDED(showFileDialog(dialog, owner))) {
        if (allowMultiple) {
            IShellItemArray *items = nullptr;
            if (SUCCEEDED(dialog->GetResults(&items))) {
                DWORD count = 0;
                if (SUCCEEDED(items->GetCount(&count))) {
                    for (DWORD i = 0; i < count; ++i) {
                        IShellItem *item = nullptr;
                        if (FAILED(items->GetItemAt(i, &item)))
                            continue;
                        const QString path = pathOfShellItem(item);
                        if (!path.isEmpty())
                            paths.append(path);
                        item->Release();
                    }
                }
                items->Release();
            }
        } else {
            IShellItem *item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item))) {
                const QString path = pathOfShellItem(item);
                if (!path.isEmpty())
                    paths.append(path);
                item->Release();
            }
        }
    }

    dialog->Release();
    if (uninitialize)
        CoUninitialize();
    return paths;
}

const COMDLG_FILTERSPEC *mediaFilters(UINT *count)
{
    static const COMDLG_FILTERSPEC filters[] = {
        {L"Video files", L"*.mp4;*.mkv;*.avi;*.mov;*.webm;*.m4v;*.flv;*.wmv;*.ts;*.mpg;*.mpeg"},
        {L"Audio files", L"*.mp3;*.flac;*.wav;*.ogg;*.opus;*.m4a;*.aac;*.wma"},
        {L"All files", L"*.*"}
    };
    *count = ARRAYSIZE(filters);
    return filters;
}

} // namespace

NativeWindowWin32::NativeWindowWin32(QObject *parent)
    : NativeWindowBase(parent)
{
}

NativeWindowWin32::~NativeWindowWin32()
{
    // Restore Qt's window procedure before this object (which owns the
    // subclass state) goes away; a stray staticWndProc into a dead instance
    // would crash on the next message. The overlay is created and destroyed
    // on the GUI thread (this object lives on the stack in main).
    if (s_instance == this && s_subclassedHwnd && IsWindow(s_subclassedHwnd)) {
        SetWindowLongPtrW(s_subclassedHwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(s_originalProc));
    }
    s_instance = nullptr;
    s_subclassedHwnd = nullptr;
    s_originalProc = nullptr;
    if (m_edgeCover)
        DestroyWindow(m_edgeCover);
}

void NativeWindowWin32::attach(QQuickWindow *window)
{
    NativeWindowBase::attach(window);
    if (!m_window)
        return;

    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    if (!hwnd)
        return;

    // Native resize borders: subclass the window procedure (see
    // staticWndProc below). A QAbstractNativeEventFilter turned out not to
    // see mouse button messages for this window at all on Qt 6.8 — the
    // hit-test answers never reached the system either (no sizing cursor),
    // while QML still received the presses. The subclass sees every message.
    // Guard against a repeated attach(): restore before re-subclassing.
    if (s_subclassedHwnd && s_originalProc) {
        SetWindowLongPtrW(s_subclassedHwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(s_originalProc));
    }
    s_instance = this;
    s_subclassedHwnd = hwnd;
    s_originalProc = reinterpret_cast<SubclassedProc>(
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC,
                          reinterpret_cast<LONG_PTR>(&NativeWindowWin32::staticWndProc)));

    // Snap needs a sizing frame; added after the subclass is in place so
    // WM_NCCALCSIZE already keeps the window visually frameless.
    applyFrameStyle(true);

    BOOL immersiveDark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE,
                          &immersiveDark, sizeof(immersiveDark));

    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE,
                          &corner, sizeof(corner));

    // Kill the DWM zoom animation on show/hide/minimize/restore/fullscreen:
    // on a video player it reads as a sluggish fullscreen toggle.
    BOOL disableTransitions = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED,
                          &disableTransitions, sizeof(disableTransitions));
}

// Custom frame, native window. Qt::FramelessWindowHint gives a WS_POPUP
// window, and Windows only offers Aero Snap (drag to an edge or corner, drag
// to the top to maximize, Snap Layouts, Win+Arrow) to windows with a sizing
// frame. So the window carries WS_THICKFRAME|WS_CAPTION (frameStyle()) and
// the subclassed window procedure keeps it looking frameless:
//   - WM_NCCALCSIZE makes the whole window client area, in every state;
//   - a maximized window is pinned to the monitor's work area (see the
//     WM_WINDOWPOSCHANGING case for why not the usual off-screen borders);
//   - WM_NCHITTEST answers the sizing codes over an 8px (physical) border
//     zone, so DefWindowProc runs the native sizing loop, and HTMAXBUTTON
//     over the caption maximize button, which is what opens the Windows 11
//     Snap Layouts flyout on hover;
//   - the caption drag stays in QML: QWindow::startSystemMove posts
//     SC_MOVE|HTCAPTION, the same move loop a native caption runs, which
//     snaps once the window has WS_THICKFRAME.
// Fullscreen and the mini player drop the frame styles again.
namespace {

constexpr DWORD kSnapFrameStyles = WS_THICKFRAME | WS_CAPTION;

WindowFrame::Rect frameRect(const RECT &r)
{
    return {r.left, r.top, r.right, r.bottom};
}

LRESULT hitCode(WindowFrame::Hit hit)
{
    using WindowFrame::Hit;
    switch (hit) {
    case Hit::Left: return HTLEFT;
    case Hit::Right: return HTRIGHT;
    case Hit::Top: return HTTOP;
    case Hit::Bottom: return HTBOTTOM;
    case Hit::TopLeft: return HTTOPLEFT;
    case Hit::TopRight: return HTTOPRIGHT;
    case Hit::BottomLeft: return HTBOTTOMLEFT;
    case Hit::BottomRight: return HTBOTTOMRIGHT;
    case Hit::MaximizeButton: return HTMAXBUTTON;
    case Hit::Client: break;
    }
    return HTCLIENT;
}

Qt::Edges edgesForHit(LRESULT hit)
{
    Qt::Edges edges;
    if (hit == HTTOP || hit == HTTOPLEFT || hit == HTTOPRIGHT)
        edges |= Qt::TopEdge;
    if (hit == HTBOTTOM || hit == HTBOTTOMLEFT || hit == HTBOTTOMRIGHT)
        edges |= Qt::BottomEdge;
    if (hit == HTLEFT || hit == HTTOPLEFT || hit == HTBOTTOMLEFT)
        edges |= Qt::LeftEdge;
    if (hit == HTRIGHT || hit == HTTOPRIGHT || hit == HTBOTTOMRIGHT)
        edges |= Qt::RightEdge;
    return edges;
}

HCURSOR cursorForHit(LRESULT hit)
{
    switch (hit) {
    case HTTOP:
    case HTBOTTOM:
        return LoadCursorW(nullptr, IDC_SIZENS);
    case HTLEFT:
    case HTRIGHT:
        return LoadCursorW(nullptr, IDC_SIZEWE);
    case HTTOPLEFT:
    case HTBOTTOMRIGHT:
        return LoadCursorW(nullptr, IDC_SIZENWSE);
    case HTTOPRIGHT:
    case HTBOTTOMLEFT:
        return LoadCursorW(nullptr, IDC_SIZENESW);
    default:
        return nullptr;
    }
}

bool matchesDisplaySize(int width, int height)
{
    struct Dimensions { int width; int height; bool matches; } size{width, height, false};
    EnumDisplayMonitors(nullptr, nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
            auto &size = *reinterpret_cast<Dimensions *>(data);
            MONITORINFO info{};
            info.cbSize = sizeof(info);
            if (GetMonitorInfoW(monitor, &info)
                && size.width == info.rcMonitor.right - info.rcMonitor.left
                && size.height == info.rcMonitor.bottom - info.rcMonitor.top) {
                size.matches = true;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&size));
    return size.matches;
}

// Edges of <monitor> with an auto-hide taskbar. Only asked when the work
// area is the whole monitor: a visible taskbar already reduces it, and
// SHAppBarMessage is a round trip to Explorer.
unsigned autoHideEdges(const MONITORINFO &info)
{
    if (!EqualRect(&info.rcWork, &info.rcMonitor))
        return 0;
    struct { UINT abe; unsigned edge; } const edges[] = {
        {ABE_LEFT, WindowFrame::EdgeLeft}, {ABE_TOP, WindowFrame::EdgeTop},
        {ABE_RIGHT, WindowFrame::EdgeRight}, {ABE_BOTTOM, WindowFrame::EdgeBottom}};
    unsigned found = 0;
    for (const auto &e : edges) {
        APPBARDATA data{};
        data.cbSize = sizeof(data);
        data.uEdge = e.abe;
        data.rc = info.rcMonitor;
        if (SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &data))
            found |= e.edge;
    }
    return found;
}

// A maximized window's placement: the work area of the monitor the
// proposed rectangle is on (WindowFrameMath.h maximizedRect).
bool maximizedPlacement(const RECT &proposed, RECT *out)
{
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(MonitorFromRect(&proposed, MONITOR_DEFAULTTONEAREST), &info))
        return false;
    if (!WindowFrame::isMaximizePlacement(frameRect(proposed), frameRect(info.rcWork)))
        return false;
    const WindowFrame::Rect r = WindowFrame::maximizedRect(
        frameRect(info.rcMonitor), frameRect(info.rcWork), autoHideEdges(info));
    *out = RECT{r.left, r.top, r.right, r.bottom};
    return true;
}

// A QtQuick.Controls popup (context menu, track/chapter pickers) is open:
// it may cover the caption, so the native maximize region must not answer
// through it. Popups live in the window's QQuickOverlay, a child of the
// root item that holds visible items only while one is shown.
bool popupOpen(QQuickWindow *window)
{
    QQuickItem *root = window && window->contentItem() ? window->contentItem()->parentItem() : nullptr;
    if (!root)
        return false;
    for (QQuickItem *layer : root->childItems()) {
        if (!layer->inherits("QQuickOverlay") || !layer->isVisible())
            continue;
        for (QQuickItem *popup : layer->childItems()) {
            if (popup->isVisible())
                return true;
        }
    }
    return false;
}

void trackNonClientLeave(HWND hwnd)
{
    TRACKMOUSEEVENT track{};
    track.cbSize = sizeof(track);
    track.dwFlags = TME_LEAVE | TME_NONCLIENT;
    track.hwndTrack = hwnd;
    TrackMouseEvent(&track);
}

using IsWindowArrangedFn = BOOL (WINAPI *)(HWND);
IsWindowArrangedFn isWindowArrangedFn()
{
    // user32 export since Windows 10 (1903 per the review; undocumented
    // before). Older SDK headers do not declare it. Without it a snapped
    // window counts as a normal one: the auto-fit may resize it and quit
    // saves the snapped rectangle, as before Snap support.
    static const auto fn = reinterpret_cast<IsWindowArrangedFn>(reinterpret_cast<void *>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "IsWindowArranged")));
    return fn;
}

// Snapped (arranged) but not maximized or minimized.
bool isArranged(HWND hwnd)
{
    const IsWindowArrangedFn arranged = isWindowArrangedFn();
    return hwnd && arranged && !IsZoomed(hwnd) && !IsIconic(hwnd) && arranged(hwnd);
}

} // namespace

// Subclass state. One window per process (the QML main window); a static
// instance pointer is sufficient and keeps staticWndProc a plain WNDPROC.
NativeWindowWin32 *NativeWindowWin32::s_instance = nullptr;
HWND NativeWindowWin32::s_subclassedHwnd = nullptr;
NativeWindowWin32::SubclassedProc NativeWindowWin32::s_originalProc = nullptr;

long long NativeWindowWin32::staticWndProc(HWND__ *hwndRaw,
                                           unsigned int message,
                                           unsigned long long wParam,
                                           long long lParam)
{
    const HWND hwnd = static_cast<HWND>(hwndRaw);
    NativeWindowWin32 *self = s_instance;
    if (!self || !self->m_window || hwnd != s_subclassedHwnd)
        return DefWindowProcW(hwnd, message, static_cast<WPARAM>(wParam),
                              static_cast<LPARAM>(lParam));

    const auto chain = [&]() -> LRESULT {
        return CallWindowProcW(reinterpret_cast<WNDPROC>(s_originalProc), hwnd,
                               message, static_cast<WPARAM>(wParam),
                               static_cast<LPARAM>(lParam));
    };

    switch (message) {
    case WM_NCCALCSIZE:
        // The client area is the whole window in every state: nothing of
        // WS_THICKFRAME/WS_CAPTION is drawn. Qt skips frame margins for
        // frameless windows, so its geometry stays the window rectangle.
        // (wParam TRUE: rgrc[0] left as proposed; FALSE: the RECT likewise.)
        return 0;
    case WM_STYLECHANGING:
        // Qt rewrites GWL_STYLE on some flag/state changes; keep the snap
        // frame bits in step with fullscreen / mini player instead.
        if (static_cast<int>(wParam) == GWL_STYLE) {
            auto *styles = reinterpret_cast<STYLESTRUCT *>(lParam);
            if (styles)
                styles->styleNew = self->frameStyle(styles->styleNew);
        }
        return chain();
    case WM_DESTROY:
        // A close (Alt+F4, taskbar) destroys the native window before
        // aboutToQuit saves the geometry; keep what it restores to.
        self->m_restoreAtDestroy = self->restoreGeometryOf(hwnd);
        self->setMaximizeButtonState({});
        return chain();
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE:
    case WM_LBUTTONUP:
        // Interrupted or finished elsewhere: no stuck caption button press.
        self->setMaximizeButtonState({});
        return chain();
    case WM_ACTIVATEAPP:
        if (!wParam)
            self->setMaximizeButtonState({});
        return chain();
    default:
        break;
    }

    if (self->m_fullscreen)
        return chain();
    const bool zoomed = IsZoomed(hwnd) != FALSE;

    if (message == WM_WINDOWPOSCHANGING) {
        auto *position = reinterpret_cast<WINDOWPOS *>(lParam);
        const bool keepsSize = position && (position->flags & SWP_NOSIZE) != 0;
        const bool keepsPos = position && (position->flags & SWP_NOMOVE) != 0;
        RECT current{};
        if (!position || (keepsSize && keepsPos) || !GetWindowRect(hwnd, &current))
            return chain();
        const int width = keepsSize ? current.right - current.left : position->cx;
        const int height = keepsSize ? current.bottom - current.top : position->cy;
        if (zoomed) {
            // Maximized: the work area exactly, not Windows' default of the
            // monitor plus off-screen sizing borders. Qt 6.8 resizes a zoomed
            // frameless window to the work-area size itself (and measures
            // frame margins whenever client and window sizes differ), so the
            // usual "inset the client by the border" would fight it and
            // clip the content. Placing the window here also covers
            // Windows-initiated maximizes (drag to top, Win+Up, monitor and
            // taskbar changes) and the taskbar-on-top/left case Qt misplaces.
            const int x = keepsPos ? current.left : position->x;
            const int y = keepsPos ? current.top : position->y;
            const RECT proposed{x, y, x + width, y + height};
            RECT target{};
            if (maximizedPlacement(proposed, &target)) {
                position->x = target.left;
                position->y = target.top;
                position->cx = target.right - target.left;
                position->cy = target.bottom - target.top;
                position->flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
            }
            return chain();
        }
        if (self->m_window->flags().testFlag(Qt::FramelessWindowHint)) {
            // A windowed 1080p surface can exactly match a secondary 1080p
            // display while being dragged from a larger monitor. Drivers
            // can classify that surface as fullscreen despite unchanged
            // Qt/Win32 state. Apply the same +1 physical pixel guard used by
            // explicit fullscreen before Windows commits the new bounds.
            // Compare every monitor: the majority monitor changes mid-drag.
            if (width > 0 && height > 0 && matchesDisplaySize(width, height)) {
                position->cx = width;
                position->cy = height + 1;
                position->flags &= ~SWP_NOSIZE;
            }
        }
        // Let Qt own geometry/DPI notification and normal move/resize behavior.
        return chain();
    }

    switch (message) {
    case WM_NCHITTEST:
    case WM_SETCURSOR: {
        // WM_NCHITTEST packs signed screen coordinates in lParam (negative
        // on monitors left of / above the primary); GET_X/Y_LPARAM
        // sign-corrects them. WM_SETCURSOR's lParam is a hit-code/message
        // pair instead — take the live cursor position.
        POINT pt{GET_X_LPARAM(static_cast<LPARAM>(lParam)),
                 GET_Y_LPARAM(static_cast<LPARAM>(lParam))};
        if (message == WM_SETCURSOR && !GetCursorPos(&pt))
            return chain();
        RECT windowRect{};
        if (!GetWindowRect(hwnd, &windowRect))
            return chain();
        // Screen coordinates are physical pixels; scale the logical zones.
        const qreal dpr = self->m_window->devicePixelRatio();
        const auto window = frameRect(windowRect);
        // Qt renders the whole window at this one ratio (updated on
        // WM_DPICHANGED), so it maps QML's rectangle even across monitors.
        const auto button = self->m_snapEnabled && !popupOpen(self->m_window)
            ? WindowFrame::toScreen(window, self->m_maxButtonX, self->m_maxButtonY,
                                    self->m_maxButtonWidth, self->m_maxButtonHeight, dpr)
            : WindowFrame::Rect{};
        const LRESULT hit = hitCode(WindowFrame::hitTest(
            pt.x, pt.y, window, static_cast<LONG>(qRound(8.0 * dpr)), !zoomed, button));
        if (message == WM_NCHITTEST)
            return hit == HTCLIENT ? chain() : hit;
        // WM_SETCURSOR: QML's cursor must not win over the sizing cursor.
        if (const HCURSOR cursor = cursorForHit(hit)) {
            SetCursor(cursor);
            return TRUE;
        }
        return chain();
    }
    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        // wParam is this window's own WM_NCHITTEST answer.
        if (wParam == HTMAXBUTTON) {
            // Not DefWindowProc: it would track the button and maximize
            // natively, bypassing the QML caption (fullscreen exit, F22
            // pre-maximize geometry). The click is reported on release; a
            // press without a preceding hover (touch) still gets a leave.
            trackNonClientLeave(hwnd);
            WindowFrame::CaptionButton next = self->m_maxButton;
            next.press();
            self->setMaximizeButtonState(next);
            return 0;
        }
        if (message == WM_NCLBUTTONDOWN
            && !(GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_THICKFRAME)) {
            // No sizing frame (mini player): DefWindowProc runs no sizing
            // loop for the border codes, so start it the Qt way.
            const Qt::Edges edges = edgesForHit(static_cast<LRESULT>(wParam));
            if (edges != Qt::Edges()) {
                self->startResize(static_cast<int>(edges.toInt()));
                return 0;
            }
        }
        // Border codes: DefWindowProc's native sizing loop (WS_THICKFRAME),
        // which also does the vertical-maximize snap at the screen edge.
        break;
    case WM_NCLBUTTONUP: {
        // Released off the button (another frame zone) cancels the press.
        WindowFrame::CaptionButton next = self->m_maxButton;
        const bool click = next.release(wParam == HTMAXBUTTON);
        self->setMaximizeButtonState(next);
        if (wParam != HTMAXBUTTON)
            break;
        // Queued: the caption toggles maximize, which must not run inside
        // this message.
        if (click)
            QMetaObject::invokeMethod(self, &INativeWindow::maximizeButtonClicked,
                                      Qt::QueuedConnection);
        return 0;
    }
    case WM_NCMOUSEMOVE: {
        if (wParam == HTMAXBUTTON && !self->m_maxButton.hovered)
            trackNonClientLeave(hwnd);
        WindowFrame::CaptionButton next = self->m_maxButton;
        next.move(wParam == HTMAXBUTTON);
        self->setMaximizeButtonState(next);
        // DefWindowProc must see it: it drives the Snap Layouts hover.
        break;
    }
    case WM_NCMOUSELEAVE:
    case WM_MOUSEMOVE:
        self->setMaximizeButtonState({});
        break;
    default:
        break;
    }

    return chain();
}

void NativeWindowWin32::setMaximizeButtonState(const WindowFrame::CaptionButton &next)
{
    if (m_maxButton == next)
        return;
    m_maxButton = next;
    emit maximizeButtonStateChanged();
}

void NativeWindowWin32::setMaximizeButtonRect(qreal x, qreal y, qreal width, qreal height)
{
    m_maxButtonX = x;
    m_maxButtonY = y;
    m_maxButtonWidth = width;
    m_maxButtonHeight = height;
    if (width <= 0 || height <= 0)
        setMaximizeButtonState({});
}

unsigned long NativeWindowWin32::frameStyle(unsigned long style) const
{
    return (m_fullscreen || !m_snapEnabled) ? (style & ~kSnapFrameStyles)
                                            : (style | kSnapFrameStyles);
}

HWND__ *NativeWindowWin32::liveHwnd() const
{
    // Only the "windows" QPA hands out HWNDs (offscreen test ids are not),
    // and winId() would create a platform window that a close destroyed.
    if (!m_window || !m_window->handle()
        || QGuiApplication::platformName() != QLatin1String("windows"))
        return nullptr;
    return reinterpret_cast<HWND>(m_window->winId());
}

void NativeWindowWin32::applyFrameStyle(bool recomputeFrame)
{
    const HWND hwnd = liveHwnd();
    if (!hwnd)
        return;
    const auto style = static_cast<unsigned long>(GetWindowLongPtrW(hwnd, GWL_STYLE));
    const unsigned long wanted = frameStyle(style);
    if (wanted == style)
        return;
    SetWindowLongPtrW(hwnd, GWL_STYLE, static_cast<LONG_PTR>(wanted));
    // Cached frame data only refreshes on SWP_FRAMECHANGED; the client area
    // is the whole window either way, so this never moves the content.
    if (recomputeFrame)
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER
                     | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void NativeWindowWin32::setSnapEnabled(bool enabled)
{
    if (m_snapEnabled == enabled)
        return;
    m_snapEnabled = enabled;
    if (!enabled)
        setMaximizeButtonState({});
    applyFrameStyle(true);
}

void NativeWindowWin32::toggleMaximize()
{
    // Qt 6.8 "maximizes" a frameless window by moving it over the work area
    // and keeps the old rectangle privately (QWindowsWindow::
    // setWindowState_sys); Windows then neither knows it is maximized (Snap,
    // drag-to-restore, the taskbar, GetWindowPlacement) nor can Qt restore
    // a maximize Windows made itself (Win+Up). Use the real thing: Qt
    // follows through WM_SIZE (SIZE_MAXIMIZED/SIZE_RESTORED), and its
    // restore rectangle stays in the window placement.
    const HWND hwnd = liveHwnd();
    if (!hwnd) {
        NativeWindowBase::toggleMaximize();
        return;
    }
    ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
}

bool NativeWindowWin32::isMaximized() const
{
    // Synchronous, unlike QWindow::visibility (posted from WM_SIZE): the
    // caption reads it right after toggleMaximize().
    const HWND hwnd = liveHwnd();
    return hwnd ? IsZoomed(hwnd) != FALSE : NativeWindowBase::isMaximized();
}

bool NativeWindowWin32::isSnapped() const
{
    return !m_fullscreen && isArranged(liveHwnd());
}

QRect NativeWindowWin32::restoreGeometry() const
{
    const HWND hwnd = liveHwnd();
    if (!hwnd)
        return m_window && !m_window->handle() ? m_restoreAtDestroy : QRect();
    return restoreGeometryOf(hwnd);
}

QRect NativeWindowWin32::restoreGeometryOf(HWND__ *hwndRaw) const
{
    const HWND hwnd = static_cast<HWND>(hwndRaw);
    // Not through liveHwnd(): at WM_DESTROY Qt may already have dropped
    // its platform window pointer while the HWND is still valid.
    if (!m_window || m_fullscreen || !hwnd || (!IsZoomed(hwnd) && !isArranged(hwnd)))
        return {};
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(placement);
    RECT current{};
    if (!GetWindowPlacement(hwnd, &placement) || !GetWindowRect(hwnd, &current))
        return {};
    // rcNormalPosition is the restore rectangle (for a snapped window, the
    // pre-snap one) in workspace coordinates: offset by the work area.
    RECT normal = placement.rcNormalPosition;
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(MonitorFromRect(&normal, MONITOR_DEFAULTTONEAREST), &info))
        OffsetRect(&normal, info.rcWork.left - info.rcMonitor.left,
                   info.rcWork.top - info.rcMonitor.top);
    // Physical -> logical through the window's own mapping (client area =
    // window rectangle); exact on the window's screen.
    const qreal dpr = m_window->devicePixelRatio();
    const QRect logical = m_window->geometry();
    return QRect(logical.x() + qRound((normal.left - current.left) / dpr),
                 logical.y() + qRound((normal.top - current.top) / dpr),
                 qRound((normal.right - normal.left) / dpr),
                 qRound((normal.bottom - normal.top) / dpr));
}

bool NativeWindowWin32::animationsEnabled() const
{
    // Windows "Animation effects" toggle (Win11: Settings > Accessibility >
    // Visual effects; older: "Show window contents while dragging" family
    // of client-area animation preferences).
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0))
        return enabled != FALSE;
    return true;
}

void NativeWindowWin32::applyAlwaysOnTop()
{
    // Runs on visibility changes, including the close that destroys the
    // native window: never recreate it from here.
    const HWND hwnd = liveHwnd();
    if (!hwnd)
        return;
    // QWindow::setFlag can rebuild a native window. Preserve the subclass,
    // resize border and DWM styling by changing only the native z-order.
    SetWindowPos(hwnd, m_alwaysOnTop || m_fullscreen ? HWND_TOPMOST : HWND_NOTOPMOST,
                 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void NativeWindowWin32::setFullscreenWindow(bool enabled,
                                             int restoreX, int restoreY,
                                             int restoreWidth, int restoreHeight)
{
    // Track fullscreen before any geometry work: while the 1px-extended
    // fullscreen geometry is up, WM_NCHITTEST must never claim a resize
    // zone (see staticWndProc).
    m_fullscreen = enabled;
    // The taskbar only gives way to a monitor-sized window without a
    // caption/sizing frame, and fullscreen must not snap: drop the snap
    // frame styles for the duration (the enter path's SWP_FRAMECHANGED
    // below applies them; the exit path refreshes the frame deferred).
    applyFrameStyle(false);
    if (enabled)
        setMaximizeButtonState({});

    if (!m_window)
        return;

    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    if (!hwnd)
        return;

    // A manually sized borderless window keeps mpv out of exclusive/game
    // fullscreen, but still needs native monitor geometry and z-order to
    // cover the taskbar. Rounded DWM corners would otherwise expose a few
    // pixels of the application underneath.
    DWM_WINDOW_CORNER_PREFERENCE corner = enabled
        ? DWMWCP_DONOTROUND
        : DWMWCP_ROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE,
                          &corner, sizeof(corner));

    if (enabled) {
        // From a native maximize: Qt 6.8 puts a zoomed frameless window back
        // on the work area at every WM_SIZE (QWindowsWindow::handleResized),
        // which would undo the monitor rectangle below and show the taskbar.
        // Drop WS_MAXIMIZE without moving; the SetWindowPos below then lands
        // as SIZE_RESTORED, as from a normal window. QML has already saved
        // the normal rectangle and re-maximizes on exit (savedGeo.maximized).
        if (IsZoomed(hwnd))
            SetWindowLongPtrW(hwnd, GWL_STYLE, GetWindowLongPtrW(hwnd, GWL_STYLE) & ~WS_MAXIMIZE);
        MONITORINFO monitorInfo{};
        monitorInfo.cbSize = sizeof(monitorInfo);
        const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        if (!GetMonitorInfoW(monitor, &monitorInfo))
            return;

        const RECT &area = monitorInfo.rcMonitor;
        // The swapchain must not match the display size exactly, or the
        // NVIDIA driver classifies the borderless window as a full-screen
        // surface and G-SYNC ("full screen mode only") power-cycles the
        // display on every toggle (CONTRACTS.md 2026-08-31 resolution
        // record). Two ways to break the exact match:
        //   - extend (below): cover the monitor fully and hang 1px off the
        //     bottom edge — seamless, no auxiliary window (user preference);
        //   - shrink: 1px gap at the top edge plus the black edge-cover
        //     overlay window (kept below as the fallback).
        // If the display ever blanks on toggle again, the driver started
        // classifying over-extended windows too; flip kExtendOnePixel.
        // Extend is user-confirmed flicker-free on this machine (RTX 3070,
        // G-SYNC "full screen mode only") 2026-09-02.
        constexpr bool kExtendOnePixel = true;
        if (kExtendOnePixel) {
            SetWindowPos(hwnd, HWND_TOPMOST,
                         area.left, area.top,
                         area.right - area.left,
                         (area.bottom - area.top) + 1,
                         SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
            if (m_edgeCover)
                ShowWindow(m_edgeCover, SW_HIDE);
        } else {
            SetWindowPos(hwnd, HWND_TOPMOST,
                         area.left, area.top + 1,
                         area.right - area.left, (area.bottom - area.top) - 1,
                         SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);

            // Hide the 1px seam: a plain topmost black strip over the
            // uncovered row, layered so it can be made click-through. No
            // swapchain, so the driver's classification of the main window
            // is untouched.
            if (ensureEdgeCoverClass()) {
                const int coverWidth = area.right - area.left;
                if (!m_edgeCover) {
                    m_edgeCover = CreateWindowExW(
                        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE
                            | WS_EX_LAYERED | WS_EX_TRANSPARENT,
                        kEdgeCoverClassName, L"", WS_POPUP,
                        area.left, area.top, coverWidth, 1,
                        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
                    if (m_edgeCover)
                        SetLayeredWindowAttributes(m_edgeCover, 0, 255, LWA_ALPHA);
                } else {
                    SetWindowPos(m_edgeCover, nullptr, area.left, area.top,
                                 coverWidth, 1, SWP_NOACTIVATE | SWP_NOOWNERZORDER);
                }
                if (m_edgeCover) {
                    ShowWindow(m_edgeCover, SW_SHOWNOACTIVATE);
                    // Deterministic z-order: the cover sits directly above
                    // the main topmost window.
                    SetWindowPos(hwnd, m_edgeCover, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE
                                 | SWP_NOOWNERZORDER);
                }
            }
        }
    } else {
        if (m_edgeCover)
            ShowWindow(m_edgeCover, SW_HIDE);
        // Plain z-order drop: the frame is not actually changing on restore,
        // and forcing a frame recompute here (SWP_FRAMECHANGED) plus a
        // synchronous activation made some fullscreen exits stall 300-800 ms
        // in the middle of the QML click handler. The enter path keeps
        // SWP_FRAMECHANGED — there the window really does change shape.
        SetWindowPos(hwnd, m_alwaysOnTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOOWNERZORDER | SWP_NOACTIVATE);
        // QML window coordinates are device-independent; let Qt translate
        // them back to native pixels when restoring on a scaled display.
        m_window->setGeometry(restoreX, restoreY, restoreWidth, restoreHeight);
        // Activate after the geometry settles instead of inside the same
        // window-manager round trip.
        // The frame refresh for the restored snap styles waits with it,
        // outside the click handler.
        QTimer::singleShot(0, m_window, [window = m_window, hwnd] {
            if (!window)
                return;
            if (IsWindow(hwnd))
                SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                             SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER
                             | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            window->requestActivate();
        });
    }
}

QString NativeWindowWin32::openMediaFileDialog() const
{
    const QStringList paths = openMediaFilesDialog();
    return paths.isEmpty() ? QString() : paths.first();
}

QStringList NativeWindowWin32::openMediaFilesDialog() const
{
    UINT filterCount = 0;
    const COMDLG_FILTERSPEC *filters = mediaFilters(&filterCount);
    const HWND owner = m_window
        ? reinterpret_cast<HWND>(m_window->winId())
        : nullptr;
    QStringList paths = openFileDialog(owner, L"Open media", filters,
                                       filterCount, /*allowMultiple=*/true);

    // The shell hands results back in selection order, which is whatever the
    // user happened to click. Sort the way the playlist does (F16 sibling
    // enqueue) so picking ten episodes queues them 1,2,...,10 and not
    // 1,10,2 — same QCollator numeric mode, same case-insensitivity, same
    // "C" locale fallback (see PlayerController::siblingMediaFiles).
    if (paths.size() > 1) {
        QLocale sortLocale = QLocale::system();
        if (sortLocale.language() == QLocale::C)
            sortLocale = QLocale(QLocale::English);
        QCollator collator{sortLocale};
        collator.setNumericMode(true);
        collator.setCaseSensitivity(Qt::CaseInsensitive);
        std::sort(paths.begin(), paths.end(),
                  [&collator](const QString &a, const QString &b) {
                      return collator.compare(a, b) < 0;
                  });
    }
    return paths;
}

QString NativeWindowWin32::openShaderFileDialog() const
{
    static const COMDLG_FILTERSPEC filters[] = {
        {L"Shaders", L"*.glsl;*.hook"},
        {L"All files", L"*.*"}
    };
    const HWND owner = m_window
        ? reinterpret_cast<HWND>(m_window->winId())
        : nullptr;
    const QStringList paths = openFileDialog(owner, L"Apply shader", filters,
                                             ARRAYSIZE(filters),
                                             /*allowMultiple=*/false);
    return paths.isEmpty() ? QString() : paths.first();
}

QString NativeWindowWin32::openSubtitleFileDialog() const
{
    static const COMDLG_FILTERSPEC filters[] = {
        {L"Subtitle files", L"*.srt;*.ass;*.ssa;*.vtt;*.sub;*.idx;*.sup;*.smi;*.txt"},
        {L"All files", L"*.*"}
    };
    const HWND owner = m_window
        ? reinterpret_cast<HWND>(m_window->winId())
        : nullptr;
    const QStringList paths = openFileDialog(owner, L"Load subtitles", filters,
                                             ARRAYSIZE(filters),
                                             /*allowMultiple=*/false);
    return paths.isEmpty() ? QString() : paths.first();
}

void NativeWindowWin32::cancelFileDialog()
{
    if (activeFileDialog) activeFileDialog->Close(HRESULT_FROM_WIN32(ERROR_CANCELLED));
}

QString NativeWindowWin32::openFolderDialog() const
{
    const HRESULT initResult = CoInitializeEx(
        nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(initResult) && initResult != RPC_E_CHANGED_MODE)
        return {};

    const bool uninitialize = SUCCEEDED(initResult);
    IFileOpenDialog *dialog = nullptr;
    const HRESULT createResult = CoCreateInstance(
        CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&dialog));
    if (FAILED(createResult)) {
        if (uninitialize)
            CoUninitialize();
        return {};
    }

    FILEOPENDIALOGOPTIONS options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        options |= FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST
                   | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR | FOS_PICKFOLDERS;
        dialog->SetOptions(options);
    }
    dialog->SetTitle(L"Select folder");

    const HWND owner = m_window
        ? reinterpret_cast<HWND>(m_window->winId())
        : nullptr;
    QString path;
    if (SUCCEEDED(showFileDialog(dialog, owner))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            path = pathOfShellItem(item);
            item->Release();
        }
    }

    dialog->Release();
    if (uninitialize)
        CoUninitialize();
    return path;
}


void NativeWindowWin32::setPlaybackActive(bool playing, bool hasVideo)
{
    // ES_CONTINUOUS makes the request stick until the next call from this
    // thread; always called from the GUI thread. Audio-only playback keeps
    // the machine awake but lets the display turn off.
    EXECUTION_STATE flags = ES_CONTINUOUS;
    if (playing) {
        flags |= ES_SYSTEM_REQUIRED;
        if (hasVideo)
            flags |= ES_DISPLAY_REQUIRED;
    }
    if (SetThreadExecutionState(flags) == 0)
        qWarning("native: SetThreadExecutionState failed (playing=%d)", playing);
}

void NativeWindowWin32::allowForegroundHandoff(qint64 processId)
{
    // Windows only lets the foreground process hand focus to another one.
    // Grant it to the receiving window only. ASFW_ANY remains for an unknown
    // receiver: an over-broad grant (consumed by the next window to ask) is
    // safer than opening the file behind Explorer, which is the bug it fixes.
    const DWORD target = processId > 0 ? DWORD(processId) : ASFW_ANY;
    const BOOL granted = AllowSetForegroundWindow(target);
    const unsigned long error = granted ? 0 : GetLastError(); // 5: we were not foreground either
    qInfo("foreground: handoff grant to %s %lld ok=%d err=%lu",
          processId > 0 ? "pid" : "any", static_cast<long long>(processId), granted ? 1 : 0, error);
}

void NativeWindowWin32::raiseToFront(const char *reason)
{
    if (!m_window || !m_window->isVisible()) {
        qInfo("foreground: %s skipped, window not visible", reason);
        return;
    }
    NativeWindowBase::raiseToFront(reason); // Restores from minimized first.
    // Only the "windows" QPA hands out HWNDs; offscreen test ids are not.
    if (QGuiApplication::platformName() != QLatin1String("windows"))
        return;
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    if (!hwnd)
        return;
    if (IsIconic(hwnd))
        ShowWindow(hwnd, SW_RESTORE);
    const BOOL set = SetForegroundWindow(hwnd);
    qInfo("foreground: %s SetForegroundWindow=%d foreground=%d", reason, set ? 1 : 0,
          GetForegroundWindow() == hwnd ? 1 : 0);
}

// A54. Explorer highlights the file itself; a folder that has gone missing
// falls back to the base class, which opens whatever parent still exists.
void NativeWindowWin32::revealInFileManager(const QString &path)
{
    const QFileInfo info(path);
    if (!info.isFile()) {
        NativeWindowBase::revealInFileManager(path);
        return;
    }
    // "/select," and the path travel as separate arguments: QProcess quotes
    // the path on its own, which is the one form Explorer parses reliably
    // for names with spaces.
    if (!QProcess::startDetached(QStringLiteral("explorer.exe"),
                                 {QStringLiteral("/select,"),
                                  QDir::toNativeSeparators(info.absoluteFilePath())}))
        NativeWindowBase::revealInFileManager(path);
}
