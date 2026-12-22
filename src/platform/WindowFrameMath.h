// Pure geometry for the Windows custom frame (NativeWindowWin32.cpp):
// border/caption-button hit-testing and the maximized-window rectangle.
// Kept free of windows.h so tests/test_windowframe.cpp can check it on any
// platform. All coordinates are physical screen pixels; rectangles are
// right/bottom exclusive like Win32 RECTs.
#pragma once

namespace WindowFrame {

struct Rect {
    long left{0};
    long top{0};
    long right{0};
    long bottom{0};

    long width() const { return right - left; }
    long height() const { return bottom - top; }
    bool isEmpty() const { return right <= left || bottom <= top; }
    bool contains(long x, long y) const
    {
        return x >= left && x < right && y >= top && y < bottom;
    }
    bool operator==(const Rect &o) const
    {
        return left == o.left && top == o.top && right == o.right && bottom == o.bottom;
    }
};

enum class Hit {
    Client,
    Left,
    Right,
    Top,
    Bottom,
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
    MaximizeButton,
};

// What sits under (x, y) on a window whose client area is the whole window.
// The resize border (`border` px inside the edge) wins over the caption
// maximize button, as on native windows, and is only offered when
// `resizable` (not while maximized). `maximizeButton` is empty while the
// caption is hidden.
inline Hit hitTest(long x, long y, const Rect &window, long border, bool resizable,
                   const Rect &maximizeButton)
{
    if (!window.contains(x, y))
        return Hit::Client;
    if (resizable) {
        const bool nearLeft = x < window.left + border;
        const bool nearRight = x >= window.right - border;
        const bool nearTop = y < window.top + border;
        const bool nearBottom = y >= window.bottom - border;
        if (nearTop && nearLeft)
            return Hit::TopLeft;
        if (nearTop && nearRight)
            return Hit::TopRight;
        if (nearBottom && nearLeft)
            return Hit::BottomLeft;
        if (nearBottom && nearRight)
            return Hit::BottomRight;
        if (nearTop)
            return Hit::Top;
        if (nearBottom)
            return Hit::Bottom;
        if (nearLeft)
            return Hit::Left;
        if (nearRight)
            return Hit::Right;
    }
    if (!maximizeButton.isEmpty() && maximizeButton.contains(x, y))
        return Hit::MaximizeButton;
    return Hit::Client;
}

// Window-relative logical rectangle (QML) -> physical screen rectangle.
inline Rect toScreen(const Rect &window, double x, double y, double width, double height,
                     double devicePixelRatio)
{
    const auto px = [devicePixelRatio](double v) {
        const double scaled = v * devicePixelRatio;
        return static_cast<long>(scaled < 0 ? scaled - 0.5 : scaled + 0.5);
    };
    if (width <= 0 || height <= 0)
        return {};
    return {window.left + px(x), window.top + px(y),
            window.left + px(x + width), window.top + px(y + height)};
}

enum Edge : unsigned {
    EdgeLeft = 1u,
    EdgeTop = 2u,
    EdgeRight = 4u,
    EdgeBottom = 8u,
};

// An auto-hide taskbar only slides out if the maximized window leaves a
// sliver of its edge uncovered; covering the whole monitor also makes the
// GPU driver treat the window as full-screen (the G-SYNC blink the
// fullscreen +1px row avoids).
constexpr long kAutoHideReserve = 2;

// The rectangle a maximized window occupies: the monitor's work area,
// minus the reserve on every edge that has an auto-hide taskbar and is not
// already reduced by a visible one. The client area is the whole window,
// so nothing hangs off-screen. A work area that is the whole monitor (no
// taskbar on it) gets the fullscreen guard instead: one row past the bottom
// edge, so the surface never exactly matches the display (G-SYNC blink, and
// Qt would report the window as FullScreen).
inline Rect maximizedRect(const Rect &monitor, const Rect &work, unsigned autoHideEdges)
{
    Rect r = work;
    if ((autoHideEdges & EdgeLeft) && r.left == monitor.left)
        r.left += kAutoHideReserve;
    if ((autoHideEdges & EdgeTop) && r.top == monitor.top)
        r.top += kAutoHideReserve;
    if ((autoHideEdges & EdgeRight) && r.right == monitor.right)
        r.right -= kAutoHideReserve;
    if ((autoHideEdges & EdgeBottom) && r.bottom == monitor.bottom)
        r.bottom -= kAutoHideReserve;
    if (r == monitor)
        r.bottom += 1;
    return r;
}

// Whether a placement proposed for a zoomed window is the maximize itself
// (Windows' own rect with off-screen borders, or Qt's work-area-sized
// correction) rather than an unrelated move: at least the work-area size.
// Measured against the work area, not maximizedRect(): the display-size
// guard makes that one row taller than Qt's correction.
inline bool isMaximizePlacement(const Rect &proposed, const Rect &work)
{
    return proposed.width() >= work.width() && proposed.height() >= work.height();
}

// Pointer state of the caption maximize button while Windows owns it as a
// native hit region (HTMAXBUTTON). There is no mouse capture: a press that
// leaves the button, is released elsewhere, or is interrupted (capture
// change, deactivation, the region going away) is cancelled, never left
// stuck, and only a release on the button clicks.
struct CaptionButton {
    bool hovered{false};
    bool pressed{false};

    void move(bool overButton)
    {
        hovered = overButton;
        pressed = pressed && overButton;
    }
    void press()
    {
        hovered = true;
        pressed = true;
    }
    // True when this release is a click.
    bool release(bool overButton)
    {
        const bool click = pressed && overButton;
        pressed = false;
        hovered = overButton;
        return click;
    }
    void cancel()
    {
        hovered = false;
        pressed = false;
    }
    bool operator==(const CaptionButton &o) const
    {
        return hovered == o.hovered && pressed == o.pressed;
    }
};

} // namespace WindowFrame
