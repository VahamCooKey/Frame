// CONTRACT v9 — owned by lead. Amend via CONTRACTS.md only.
// v9: Windows Snap. The frameless window carries WS_THICKFRAME|WS_CAPTION
//     (client area = whole window via WM_NCCALCSIZE) so Aero Snap, Snap
//     Layouts and Win+Arrow work; INativeWindow v5's snap members are
//     implemented here. Fullscreen and the mini player drop those styles.
//     toggleMaximize()/isMaximized() are native (SW_MAXIMIZE / IsZoomed):
//     Qt 6.8's frameless "maximize" only moves the window over the work
//     area, which neither Windows nor Snap see as maximized.
// v8: amendment A27 — cross-platform Phase 1. Base class changed from
//     INativeWindow to NativeWindowBase, which now supplies startMove(),
//     startResize(), toggleMaximize(), minimize(), isMaximized(),
//     titleBarButtons()/…Leading()/titleBarLayout(), clipboardText(),
//     primaryScreenGeometry() and the `m_window` field. This header only
//     declares the genuinely Win32 members: attach() (COM/DWM/subclass),
//     the two file dialogs, animationsEnabled(), and setFullscreenWindow().
//     beginDrag()/beginResize() and defaultTitleBarLayout() are gone — the
//     WndProc calls the inherited startMove()/startResize() directly.
// v7: amendment A26 — the QML surface moved up into INativeWindow, which is
//     now the QObject base. This class declares the same members as
//     `override`; it gained titleBarButtonsLeading() (false on Windows:
//     caption buttons are trailing) and no longer inherits QObject directly.
// v6: amendment A20 — clipboardText() (F45 open-from-clipboard).
// v5: amendment A18 — openMediaFilesDialog() (F10 multi-select open). The
//     single-path openMediaFileDialog() stays, now a first-of wrapper.
// v4: added primaryScreenGeometry() (F37 — the QML idle-size layout must
//     follow the MAIN monitor on multi-monitor setups, not whichever screen
//     the window happened to be created on).
// v3: native border resizing — the attached window's WndProc is subclassed
//     (staticWndProc + subclass state); no public API change.
// v2: added animationsEnabled() (OS animation-effects setting for QML
//     animation durations, amendment 2026-08-31).
//     Private implementation state only since: 1px edge-cover overlay HWND
//     for fullscreen (keeps the swapchain 1px short of the monitor while
//     hiding the seam; no public API change).
#pragma once
#include "NativeWindowBase.h"
#include "WindowFrameMath.h"
#include <QString>
#include <QVariantList>

struct HWND__;

class NativeWindowWin32 : public NativeWindowBase {
    Q_OBJECT
public:
    explicit NativeWindowWin32(QObject *parent = nullptr);
    ~NativeWindowWin32() override;

    void attach(QQuickWindow *window) override;

    void setFullscreenWindow(bool enabled,
                             int restoreX, int restoreY,
                             int restoreWidth, int restoreHeight) override;
    QString openMediaFileDialog() const override;
    // F10: multi-select open. Returns the picked files in natural
    // (QCollator numeric) order, not shell selection order, so a multi-pick
    // queues the way the F16 sibling enqueue does. Empty when cancelled.
    QStringList openMediaFilesDialog() const override;
    QString openShaderFileDialog() const override;
    QString openSubtitleFileDialog() const override;
    QString openFolderDialog() const override;
    void cancelFileDialog() override;

    // Reflects Windows "Animation effects" (Settings > Accessibility >
    // Visual effects). QML drives its UI animation durations from this;
    // when off, durations collapse to 0 (instant).
    bool animationsEnabled() const override;
    void revealInFileManager(const QString &path) override;
    void setPlaybackActive(bool playing, bool hasVideo) override;
    void allowForegroundHandoff(qint64 processId) override;
    void raiseToFront(const char *reason = "raise") override;

    void toggleMaximize() override;
    bool isMaximized() const override;
    bool isSnapped() const override;
    void setSnapEnabled(bool enabled) override;
    void setMaximizeButtonRect(qreal x, qreal y, qreal width, qreal height) override;
    bool maximizeButtonHovered() const override { return m_maxButton.hovered; }
    bool maximizeButtonPressed() const override { return m_maxButton.pressed; }
    QRect restoreGeometry() const override;

private:
    void applyAlwaysOnTop() override;
    // GWL_STYLE with the snap frame bits (WS_THICKFRAME|WS_CAPTION) set or
    // cleared for the current state; applyFrameStyle() writes it.
    unsigned long frameStyle(unsigned long style) const;
    void applyFrameStyle(bool recomputeFrame);
    // Emits maximizeButtonStateChanged() when <next> differs.
    void setMaximizeButtonState(const WindowFrame::CaptionButton &next);
    // The HWND only while the platform window exists. QWindow::winId()
    // CREATES one when there is none (after a close destroyed it), so the
    // quit path and late QML timers must never call it directly.
    HWND__ *liveHwnd() const;
    QRect restoreGeometryOf(HWND__ *hwnd) const;

    // Subclassed window procedure: makes the whole window client area
    // (WM_NCCALCSIZE), pins a maximized window to the work area, answers
    // WM_NCHITTEST with the sizing codes over an 8px physical border and
    // HTMAXBUTTON over the caption maximize button, and keeps the snap frame
    // styles in step (WM_STYLECHANGING). Never claims a border while
    // fullscreen or maximized. Installed in attach(), restored in the
    // destructor. One subclassed window per process (the QML main window).
    //
    // The raw fixed-width signatures mirror the Win32 WNDPROC/LRESULT types
    // (x64: WPARAM = unsigned long long, LPARAM/LRESULT = long long) so
    // this header stays free of windows.h.
    static long long staticWndProc(HWND__ *hwnd, unsigned int message,
                                   unsigned long long wParam, long long lParam);
    using SubclassedProc = long long (*)(HWND__ *, unsigned int,
                                         unsigned long long, long long);
    static NativeWindowWin32 *s_instance;
    static HWND__ *s_subclassedHwnd;
    static SubclassedProc s_originalProc;

    // Plain Win32 1px-tall topmost window covering the row the main window
    // leaves uncovered in fullscreen (NVIDIA full-screen classification
    // guard). Created/shown on enter, hidden on exit, owned by this object.
    HWND__ *m_edgeCover{nullptr};
    // Set for the duration of the fullscreen (1px-extended) geometry; blocks
    // WM_NCHITTEST resize zones so the off-screen 1px row never becomes a
    // resize grab.
    bool m_fullscreen{false};
    // Off while the mini player is up (setSnapEnabled).
    bool m_snapEnabled{true};
    // Caption maximize button, window-relative logical pixels; empty while
    // the caption is hidden.
    qreal m_maxButtonX{0};
    qreal m_maxButtonY{0};
    qreal m_maxButtonWidth{0};
    qreal m_maxButtonHeight{0};
    WindowFrame::CaptionButton m_maxButton;
    // restoreGeometry() captured at WM_DESTROY for the quit-time save.
    QRect m_restoreAtDestroy;
};
